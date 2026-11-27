// dumpstack: prints the likely call stack of a minidump's faulting thread (or a given thread).
// Scans the thread's stack memory for addresses inside loaded modules and symbolizes them with
// dbghelp (module PDBs next to the modules), innermost first. Not an unwinder: expect stale
// entries between the real frames.
// Usage: dumpstack.exe <file.dmp> [thread id] [max entries]
#define NOMINMAX
#include <windows.h>

#include <dbghelp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

struct Module {
  uint64_t base, size;
  std::wstring name;
};

std::wstring ReadString(const uint8_t* view, RVA rva) {
  const auto* string = reinterpret_cast<const MINIDUMP_STRING*>(view + rva);
  return std::wstring(string->Buffer, string->Length / 2);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return std::fprintf(stderr, "usage: dumpstack <dmp> [tid] [max]\n"), 1;
  const HANDLE file = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return std::fprintf(stderr, "open failed\n"), 1;
  const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  const auto* view = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
  if (!view) return std::fprintf(stderr, "map failed\n"), 1;
  uint32_t thread_id = argc > 2 ? uint32_t(wcstoul(argv[2], nullptr, 0)) : 0;
  const size_t max_entries = argc > 3 ? wcstoul(argv[3], nullptr, 0) : 60;

  void* stream;
  ULONG stream_size;
  MINIDUMP_DIRECTORY* directory;
  if (!thread_id &&
      MiniDumpReadDumpStream(const_cast<uint8_t*>(view), ExceptionStream, &directory, &stream,
                             &stream_size)) {
    const auto* exception = static_cast<MINIDUMP_EXCEPTION_STREAM*>(stream);
    thread_id = exception->ThreadId;
    std::printf("exception %08X at %016llX on thread %u\n",
                exception->ExceptionRecord.ExceptionCode,
                exception->ExceptionRecord.ExceptionAddress, thread_id);
  }

  std::vector<Module> modules;
  if (MiniDumpReadDumpStream(const_cast<uint8_t*>(view), ModuleListStream, &directory, &stream,
                             &stream_size)) {
    const auto* list = static_cast<MINIDUMP_MODULE_LIST*>(stream);
    for (ULONG i = 0; i < list->NumberOfModules; ++i) {
      const MINIDUMP_MODULE& m = list->Modules[i];
      modules.push_back({m.BaseOfImage, m.SizeOfImage, ReadString(view, m.ModuleNameRva)});
    }
  }

  // The thread's stack range, then its bytes from the memory lists.
  uint64_t stack_start = 0, stack_size = 0;
  if (MiniDumpReadDumpStream(const_cast<uint8_t*>(view), ThreadListStream, &directory, &stream,
                             &stream_size)) {
    const auto* list = static_cast<MINIDUMP_THREAD_LIST*>(stream);
    for (ULONG i = 0; i < list->NumberOfThreads; ++i) {
      const MINIDUMP_THREAD& t = list->Threads[i];
      if (t.ThreadId != thread_id) continue;
      stack_start = t.Stack.StartOfMemoryRange;
      stack_size = t.Stack.Memory.DataSize;
      const auto* context = reinterpret_cast<const CONTEXT*>(view + t.ThreadContext.Rva);
      std::printf("rip %016llX rsp %016llX\n", context->Rip, context->Rsp);
    }
  }
  std::vector<uint64_t> words;
  if (MiniDumpReadDumpStream(const_cast<uint8_t*>(view), Memory64ListStream, &directory, &stream,
                             &stream_size)) {
    const auto* list = static_cast<MINIDUMP_MEMORY64_LIST*>(stream);
    uint64_t offset = list->BaseRva;
    for (ULONG64 i = 0; i < list->NumberOfMemoryRanges; ++i) {
      const MINIDUMP_MEMORY_DESCRIPTOR64& range = list->MemoryRanges[i];
      const uint64_t start = std::max(range.StartOfMemoryRange, stack_start);
      const uint64_t end =
          std::min(range.StartOfMemoryRange + range.DataSize, stack_start + stack_size);
      for (uint64_t a = start; a + 8 <= end; a += 8) {
        words.push_back(*reinterpret_cast<const uint64_t*>(view + offset + (a - range.StartOfMemoryRange)));
      }
      offset += range.DataSize;
    }
  }
  if (words.empty()) {
    if (MiniDumpReadDumpStream(const_cast<uint8_t*>(view), ThreadListStream, &directory, &stream,
                               &stream_size)) {
      const auto* list = static_cast<MINIDUMP_THREAD_LIST*>(stream);
      for (ULONG i = 0; i < list->NumberOfThreads; ++i) {
        const MINIDUMP_THREAD& t = list->Threads[i];
        if (t.ThreadId != thread_id) continue;
        const auto* p = reinterpret_cast<const uint64_t*>(view + t.Stack.Memory.Rva);
        words.assign(p, p + t.Stack.Memory.DataSize / 8);
      }
    }
  }

  const HANDLE process = reinterpret_cast<HANDLE>(uintptr_t(0x1234));
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
  SymInitializeW(process, nullptr, FALSE);
  for (const Module& m : modules) {
    SymLoadModuleExW(process, nullptr, m.name.c_str(), nullptr, m.base, DWORD(m.size), nullptr, 0);
  }
  // Exception records left on the stack by earlier exceptions (code, flags, record, address,
  // parameter count, parameters), e.g. the access violation behind a terminate.
  auto describe = [&](uint64_t address) {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 511;
    DWORD64 displacement = 0;
    std::string text;
    if (SymFromAddr(process, address, &displacement, symbol)) {
      text = std::string(symbol->Name) + "+" + std::to_string(displacement);
      IMAGEHLP_LINE64 line = {sizeof(line)};
      DWORD line_displacement;
      if (SymGetLineFromAddr64(process, address, &line_displacement, &line)) {
        text += std::string("  ") + line.FileName + ":" + std::to_string(line.LineNumber);
      }
    }
    return text;
  };
  for (size_t i = 0; i + 5 < words.size(); ++i) {
    const uint32_t code = uint32_t(words[i]);
    if ((code != 0xC0000005 && code != 0xC000001D && code != 0xC0000094 && code != 0xE06D7363) ||
        uint32_t(words[i] >> 32) > 0xFF || words[i + 3] > 15) {
      continue;
    }
    std::printf("record %08X at %016llX %s, parameters %llX %016llX\n", code, words[i + 2],
                describe(words[i + 2]).c_str(), words[i + 4], words[i + 5]);
  }
  size_t printed = 0;
  for (uint64_t word : words) {
    const Module* module = nullptr;
    for (const Module& m : modules) {
      if (word >= m.base && word < m.base + m.size) module = &m;
    }
    if (!module) continue;
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 511;
    DWORD64 displacement = 0;
    const std::wstring& name = module->name;
    const std::wstring short_name = name.substr(name.find_last_of(L"\\/") + 1);
    if (SymFromAddr(process, word, &displacement, symbol)) {
      IMAGEHLP_LINE64 line = {sizeof(line)};
      DWORD line_displacement;
      if (SymGetLineFromAddr64(process, word, &line_displacement, &line)) {
        std::printf("%016llX %ls!%s+%llX  %s:%u\n", word, short_name.c_str(), symbol->Name,
                    displacement, line.FileName, line.LineNumber);
      } else {
        std::printf("%016llX %ls!%s+%llX\n", word, short_name.c_str(), symbol->Name, displacement);
      }
    } else {
      std::printf("%016llX %ls+%llX\n", word, short_name.c_str(), word - module->base);
    }
    if (++printed >= max_entries) break;
  }
  return 0;
}
