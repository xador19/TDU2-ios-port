#pragma once

// macOS and iOS: what the process used of the CPU, in the log every few seconds (cores busy, the
// share on the performance cores, watts, each cluster's clock, the busiest threads). It showed
// iOS capping an A20 Pro's performance cores at 1.44 GHz (docs/IOS_HANDOFF.md).

#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include <rex/logging/macros.h>

extern "C" int proc_pid_rusage(int pid, int flavor, rusage_info_t* buffer);

namespace tdu2::apple {

// Since the last call; any thread, one caller.
inline void LogCpuUse() {
  static mach_timebase_info_data_t timebase;
  if (!timebase.denom) mach_timebase_info(&timebase);
  const auto seconds = [](uint64_t ticks) {
    return double(ticks) * timebase.numer / timebase.denom / 1e9;
  };
  struct Sample {
    double wall = 0, cpu = 0, pcpu = 0;
    uint64_t cycles = 0, pcycles = 0, energy_nj = 0, penergy_nj = 0;
  };
  static Sample last;
  static std::unordered_map<uint64_t, double> last_threads;
  rusage_info_v6 usage = {};
  if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, reinterpret_cast<rusage_info_t*>(&usage)) != 0) {
    return;
  }
  Sample now;
  now.wall = seconds(mach_absolute_time());
  now.cpu = seconds(usage.ri_user_time + usage.ri_system_time);
  now.pcpu = seconds(usage.ri_user_ptime + usage.ri_system_ptime);
  now.cycles = usage.ri_cycles;
  now.pcycles = usage.ri_pcycles;
  now.energy_nj = usage.ri_energy_nj;
  now.penergy_nj = usage.ri_penergy_nj;
  // Each thread's CPU time, by its name.
  std::vector<std::pair<double, std::string>> busiest;
  std::unordered_map<uint64_t, double> threads;
  thread_act_array_t list = nullptr;
  mach_msg_type_number_t count = 0;
  if (task_threads(mach_task_self(), &list, &count) == KERN_SUCCESS) {
    for (mach_msg_type_number_t i = 0; i < count; ++i) {
      thread_basic_info_data_t basic;
      mach_msg_type_number_t size = THREAD_BASIC_INFO_COUNT;
      thread_identifier_info_data_t identifier;
      mach_msg_type_number_t identifier_size = THREAD_IDENTIFIER_INFO_COUNT;
      if (thread_info(list[i], THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&basic), &size) ==
              KERN_SUCCESS &&
          thread_info(list[i], THREAD_IDENTIFIER_INFO,
                      reinterpret_cast<thread_info_t>(&identifier),
                      &identifier_size) == KERN_SUCCESS) {
        const double cpu = basic.user_time.seconds + basic.user_time.microseconds / 1e6 +
                           basic.system_time.seconds + basic.system_time.microseconds / 1e6;
        threads[identifier.thread_id] = cpu;
        auto it = last_threads.find(identifier.thread_id);
        const double used = cpu - (it != last_threads.end() ? it->second : cpu);
        if (used > 0) {
          char name[64] = "";
          if (pthread_t thread = pthread_from_mach_thread_np(list[i])) {
            pthread_getname_np(thread, name, sizeof(name));
          }
          busiest.emplace_back(used, name[0] ? name : "unnamed");
        }
      }
      mach_port_deallocate(mach_task_self(), list[i]);
    }
    vm_deallocate(mach_task_self(), vm_address_t(list), count * sizeof(thread_act_t));
  }
  const double wall = now.wall - last.wall;
  if (last.wall > 0 && wall > 0) {
    const double cpu = now.cpu - last.cpu, pcpu = now.pcpu - last.pcpu;
    const double ecpu = cpu - pcpu;
    std::sort(busiest.begin(), busiest.end(), std::greater<>());
    std::string top;
    for (size_t i = 0; i < busiest.size() && i < 9; ++i) {
      top += fmt::format(" {} {:.0f}%;", busiest[i].second, 100 * busiest[i].first / wall);
    }
    REXLOG_INFO(
        "CPU: {:.2f} cores busy, {:.0f}% of it on performance cores; power {:.2f} W "
        "({:.2f} W performance cores); clocks {:.2f} GHz "
        "performance, {:.2f} GHz efficiency; threads:{}",
        cpu / wall, cpu > 0 ? 100 * pcpu / cpu : 0.0,
        double(now.energy_nj - last.energy_nj) / 1e9 / wall,
        double(now.penergy_nj - last.penergy_nj) / 1e9 / wall,
        pcpu > 0.01 ? double(now.pcycles - last.pcycles) / pcpu / 1e9 : 0.0,
        ecpu > 0.01 ? double((now.cycles - now.pcycles) - (last.cycles - last.pcycles)) / ecpu / 1e9
                    : 0.0,
        top);
  }
  last = now;
  last_threads = std::move(threads);
}

// Where every other thread is, for a start that hangs: each thread's name and its call stack
// (return addresses walked through the frame pointers while the thread is suspended, then named
// with dladdr once it runs again: nothing here allocates or logs while a thread is stopped).
inline void LogThreadStacks(const char* reason) {
#if defined(__aarch64__)
  constexpr int kMaxThreads = 96, kMaxFrames = 28;
  static uint64_t frames[kMaxThreads][kMaxFrames];
  static int frame_counts[kMaxThreads];
  static char names[kMaxThreads][32];
  thread_act_array_t list = nullptr;
  mach_msg_type_number_t count = 0;
  if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS) return;
  const thread_t self = mach_thread_self();
  const int threads = std::min<int>(int(count), kMaxThreads);
  for (int i = 0; i < threads; ++i) {
    frame_counts[i] = 0;
    names[i][0] = 0;
    if (list[i] == self) continue;
    if (pthread_t pthread = pthread_from_mach_thread_np(list[i])) {
      pthread_getname_np(pthread, names[i], sizeof(names[i]));
    }
    if (thread_suspend(list[i]) != KERN_SUCCESS) continue;
    arm_thread_state64_t state;
    mach_msg_type_number_t state_count = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(list[i], ARM_THREAD_STATE64, thread_state_t(&state), &state_count) ==
        KERN_SUCCESS) {
      const uint64_t kAddress = 0x0000FFFFFFFFFFFFull;
      int n = 0;
      frames[i][n++] = uint64_t(arm_thread_state64_get_pc(state)) & kAddress;
      frames[i][n++] = uint64_t(arm_thread_state64_get_lr(state)) & kAddress;
      uint64_t fp = uint64_t(arm_thread_state64_get_fp(state)) & kAddress;
      while (fp && n < kMaxFrames) {
        uint64_t pair[2];
        vm_size_t read = 0;
        if (vm_read_overwrite(mach_task_self(), vm_address_t(fp), sizeof(pair),
                              vm_address_t(pair), &read) != KERN_SUCCESS ||
            read != sizeof(pair)) {
          break;
        }
        const uint64_t next = pair[0] & kAddress;
        if (pair[1]) frames[i][n++] = pair[1] & kAddress;
        if (next <= fp) break;
        fp = next;
      }
      frame_counts[i] = n;
    }
    thread_resume(list[i]);
  }
  REXLOG_INFO("TDU2 thread stacks ({}): {} threads", reason, int(count));
  for (int i = 0; i < threads; ++i) {
    if (!frame_counts[i]) continue;
    std::string line;
    for (int f = 0; f < frame_counts[i]; ++f) {
      Dl_info info = {};
      const void* address = reinterpret_cast<const void*>(frames[i][f]);
      if (dladdr(address, &info) && info.dli_fname) {
        const char* image = std::strrchr(info.dli_fname, '/');
        image = image ? image + 1 : info.dli_fname;
        if (info.dli_sname) {
          line += fmt::format(" | {} {}+{}", image, std::string(info.dli_sname).substr(0, 70),
                              frames[i][f] - uint64_t(uintptr_t(info.dli_saddr)));
        } else {
          line += fmt::format(" | {}+{:X}", image,
                              frames[i][f] - uint64_t(uintptr_t(info.dli_fbase)));
        }
      } else {
        line += fmt::format(" | {:X}", frames[i][f]);
      }
    }
    REXLOG_INFO("TDU2 stack {} '{}':{}", i, names[i], line);
  }
  for (mach_msg_type_number_t i = 0; i < count; ++i) {
    mach_port_deallocate(mach_task_self(), list[i]);
  }
  vm_deallocate(mach_task_self(), vm_address_t(list), count * sizeof(thread_act_t));
  mach_port_deallocate(mach_task_self(), self);
#else
  (void)reason;
#endif
}

}  // namespace tdu2::apple
