// Sampling profiler for one thread of a running process: suspends it every
// millisecond, walks its stack, and prints the hottest functions by self and
// inclusive samples, named from the modules' PDBs.
//
// Usage: sampler <process.exe> <thread-name-substring | #tid> [seconds] [top]
//        sampler <process.exe> list [seconds]

#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

static DWORD FindProcess(const wchar_t* name) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W entry = {sizeof(entry)};
  DWORD pid = 0;
  for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
    if (!_wcsicmp(entry.szExeFile, name)) pid = entry.th32ProcessID;
  }
  CloseHandle(snap);
  return pid;
}

// Lists the process's threads with their names and CPU time used over the
// given seconds, busiest first.
static void ListThreads(DWORD pid, double seconds) {
  struct Row {
    DWORD tid;
    std::wstring name;
    ULONGLONG before = 0, after = 0;
  };
  auto cpu_time = [](HANDLE thread) {
    FILETIME create, exit, kernel, user;
    if (!GetThreadTimes(thread, &create, &exit, &kernel, &user)) return ULONGLONG(0);
    return (ULONGLONG(kernel.dwHighDateTime) << 32 | kernel.dwLowDateTime) +
           (ULONGLONG(user.dwHighDateTime) << 32 | user.dwLowDateTime);
  };
  std::vector<Row> rows;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry = {sizeof(entry)};
  for (BOOL ok = Thread32First(snap, &entry); ok; ok = Thread32Next(snap, &entry)) {
    if (entry.th32OwnerProcessID != pid) continue;
    Row row{entry.th32ThreadID};
    if (HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, row.tid)) {
      PWSTR description = nullptr;
      if (SUCCEEDED(GetThreadDescription(thread, &description)) && description) {
        row.name = description;
        LocalFree(description);
      }
      row.before = cpu_time(thread);
      CloseHandle(thread);
    }
    rows.push_back(row);
  }
  CloseHandle(snap);
  Sleep(DWORD(seconds * 1000));
  for (Row& row : rows) {
    if (HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, row.tid)) {
      row.after = cpu_time(thread);
      CloseHandle(thread);
    }
  }
  std::sort(rows.begin(), rows.end(),
            [](const Row& a, const Row& b) { return a.after - a.before > b.after - b.before; });
  for (size_t i = 0; i < rows.size() && i < 20; ++i) {
    const double percent = (rows[i].after - rows[i].before) / (seconds * 1e5);
    std::wprintf(L"%6.1f%%  tid %-6lu %ls\n", percent, rows[i].tid, rows[i].name.c_str());
  }
}

static DWORD FindThread(DWORD pid, const wchar_t* name_part) {
  // "#1234" picks a thread by id.
  if (name_part[0] == L'#') return DWORD(_wtoi(name_part + 1));
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry = {sizeof(entry)};
  DWORD found = 0;
  for (BOOL ok = Thread32First(snap, &entry); ok && !found; ok = Thread32Next(snap, &entry)) {
    if (entry.th32OwnerProcessID != pid) continue;
    HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
    if (!thread) continue;
    PWSTR description = nullptr;
    if (SUCCEEDED(GetThreadDescription(thread, &description)) && description) {
      if (wcsstr(description, name_part)) found = entry.th32ThreadID;
      LocalFree(description);
    }
    CloseHandle(thread);
  }
  CloseHandle(snap);
  return found;
}

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: sampler <process.exe> <thread-name-part> [seconds] [top]\n");
    return 1;
  }
  const double seconds = argc > 3 ? _wtof(argv[3]) : 5.0;
  int top = argc > 4 ? _wtoi(argv[4]) : 40;
  const DWORD pid = FindProcess(argv[1]);
  if (!pid) return std::fprintf(stderr, "process not found\n"), 1;
  // "list" prints the threads by CPU use instead of sampling one.
  if (!wcscmp(argv[2], L"list")) {
    ListThreads(pid, seconds);
    return 0;
  }
  const DWORD tid = FindThread(pid, argv[2]);
  if (!tid) return std::fprintf(stderr, "thread not found\n"), 1;
  HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
  HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                 THREAD_QUERY_INFORMATION, FALSE, tid);
  if (!process || !thread) return std::fprintf(stderr, "open failed\n"), 1;
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
  if (!SymInitializeW(process, nullptr, TRUE)) return std::fprintf(stderr, "SymInitialize\n"), 1;

  std::vector<std::vector<DWORD64>> stacks;
  const ULONGLONG end = GetTickCount64() + ULONGLONG(seconds * 1000);
  timeBeginPeriod(1);
  while (GetTickCount64() < end) {
    if (SuspendThread(thread) != DWORD(-1)) {
      CONTEXT context = {};
      context.ContextFlags = CONTEXT_FULL;
      if (GetThreadContext(thread, &context)) {
        std::vector<DWORD64> stack;
        STACKFRAME64 frame = {};
        frame.AddrPC = {context.Rip, 0, AddrModeFlat};
        frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
        frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
        for (int depth = 0; depth < 48; ++depth) {
          if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr,
                           SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
              !frame.AddrPC.Offset) {
            break;
          }
          stack.push_back(frame.AddrPC.Offset);
        }
        if (!stack.empty()) stacks.push_back(std::move(stack));
      }
      ResumeThread(thread);
    }
    Sleep(1);
  }
  timeEndPeriod(1);

  std::unordered_map<DWORD64, std::string> names;
  auto name_of = [&](DWORD64 address) -> const std::string& {
    auto it = names.find(address);
    if (it != names.end()) return it->second;
    char buffer[sizeof(SYMBOL_INFO) + 512] = {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 511;
    DWORD64 displacement = 0;
    std::string name;
    // A far displacement means the nearest name is just an export, not the
    // function: print the module offset instead (for a linker map).
    if (SymFromAddr(process, address, &displacement, symbol) && displacement < 0x10000) {
      name = symbol->Name;
      // Runtime helpers' names often stand for code without symbols next to them.
      if (name.rfind("_NLG", 0) == 0 || name.rfind("__", 0) == 0) {
        IMAGEHLP_MODULE64 module = {sizeof(module)};
        if (SymGetModuleInfo64(process, address, &module)) {
          char text[64];
          std::snprintf(text, sizeof(text), " (%s+0x%llx)", module.ModuleName,
                        static_cast<unsigned long long>((address - module.BaseOfImage) & ~0xFFull));
          name += text;
        }
      }
    } else {
      IMAGEHLP_MODULE64 module = {sizeof(module)};
      char text[64];
      if (SymGetModuleInfo64(process, address, &module)) {
        // Grouped by 256-byte block so one function's samples add up.
        std::snprintf(text, sizeof(text), "+0x%llx",
                      static_cast<unsigned long long>((address - module.BaseOfImage) & ~0xFFull));
        name = std::string(module.ModuleName) + text;
      } else {
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(address));
        name = text;
      }
    }
    return names.emplace(address, name).first->second;
  };
  std::unordered_map<std::string, int> self, inclusive;
  for (const auto& stack : stacks) {
    ++self[name_of(stack[0])];
    std::unordered_set<std::string> seen;
    for (DWORD64 address : stack) {
      const std::string& name = name_of(address);
      if (seen.insert(name).second) ++inclusive[name];
    }
  }
  auto print = [&](const char* title, const std::unordered_map<std::string, int>& counts) {
    std::vector<std::pair<std::string, int>> rows(counts.begin(), counts.end());
    std::sort(rows.begin(), rows.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::printf("== %s (%zu samples)\n", title, stacks.size());
    for (int i = 0; i < top && i < int(rows.size()); ++i) {
      std::printf("%5.1f%%  %s\n", 100.0 * rows[i].second / stacks.size(),
                  rows[i].first.substr(0, 160).c_str());
    }
  };
  print("self", self);
  print("inclusive", inclusive);
  // SAMPLER_CALLERS=<substring>: for samples whose leaf function's name contains it, the first
  // caller outside it (two levels, by name).
  if (const char* filter = std::getenv("SAMPLER_CALLERS")) {
    std::unordered_map<std::string, int> callers;
    for (const auto& stack : stacks) {
      if (name_of(stack[0]).find(filter) == std::string::npos) continue;
      size_t i = 1;
      while (i < stack.size() && name_of(stack[i]).find(filter) != std::string::npos) ++i;
      std::string text = i < stack.size() ? name_of(stack[i]) : "?";
      if (i + 1 < stack.size()) text = name_of(stack[i + 1]).substr(0, 70) + " > " + text;
      ++callers[text];
    }
    print(filter, callers);
  }
  // SAMPLER_CALLEES=<substring>: for samples inside the (outermost) function whose name contains
  // it, the function it called next ("(self)" for its own lines), inclusive.
  if (const char* filter = std::getenv("SAMPLER_CALLEES")) {
    std::unordered_map<std::string, int> callees;
    for (const auto& stack : stacks) {
      size_t i = stack.size();
      while (i > 0 && name_of(stack[i - 1]).find(filter) == std::string::npos) --i;
      if (!i) continue;
      ++callees[i - 1 == 0 ? std::string("(self)") : name_of(stack[i - 2])];
    }
    print(filter, callees);
  }
  // SAMPLER_LINES=<substring>: the hottest source lines of the functions whose names contain
  // it (self samples), from the PDBs' line tables.
  if (const char* filter = std::getenv("SAMPLER_LINES")) {
    std::unordered_map<std::string, int> lines;
    for (const auto& stack : stacks) {
      // Several functions: names separated by '|'.
      bool match = false;
      for (const char* part = filter; *part;) {
        const char* bar = std::strchr(part, '|');
        const std::string name(part, bar ? size_t(bar - part) : std::strlen(part));
        if (!name.empty() && name_of(stack[0]).find(name) != std::string::npos) match = true;
        part = bar ? bar + 1 : part + name.size();
      }
      if (!match) continue;
      IMAGEHLP_LINE64 line = {sizeof(line)};
      DWORD line_displacement = 0;
      char text[600];
      if (SymGetLineFromAddr64(process, stack[0], &line_displacement, &line)) {
        const char* file = std::strrchr(line.FileName, 92);  // backslash
        std::snprintf(text, sizeof(text), "%s:%lu", file ? file + 1 : line.FileName,
                      line.LineNumber);
      } else {
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(stack[0]));
      }
      ++lines[text];
    }
    if (const char* lines_top = std::getenv("SAMPLER_LINES_TOP")) top = std::atoi(lines_top);
    print(filter, lines);
  }
  return 0;
}
