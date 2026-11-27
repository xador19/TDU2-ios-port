// Dumps a loaded XEX image (decrypted + decompressed) and prints basic code statistics.
// Usage: xexdump <input.xex> [output.bin]
//        xexdump <input.xex> --bctr [window]   (histogram of instruction shapes leading into bctr)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <disasm.h>
#include <image.h>
#include <xex.h>

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        printf("usage: xexdump <input.xex> [output.bin]\n");
        return 1;
    }

    std::ifstream in(argv[1], std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), {});
    Image image = Image::ParseImage(file.data(), file.size());
    if (image.data == nullptr)
    {
        printf("failed to load %s\n", argv[1]);
        return 1;
    }

    printf("base=%08zX size=%08X entry=%08zX\n", image.base, image.size, image.entry_point);

    size_t bctr = 0, bctrl = 0, mtctr = 0, blr = 0, insns = 0;
    for (const auto& section : image.sections)
    {
        printf("  %-8s %08zX-%08zX %s\n", section.name.c_str(), section.base, section.base + section.size,
            (section.flags & SectionFlags_Code) ? "code" : "data");

        if (!(section.flags & SectionFlags_Code))
            continue;

        for (uint32_t i = 0; i + 4 <= section.size; i += 4)
        {
            uint32_t insn = be32(section.data + i);
            insns++;
            if (insn == 0x4E800420) bctr++;
            else if (insn == 0x4E800421) bctrl++;
            else if (insn == 0x4E800020) blr++;
            else if ((insn & 0xFC1FFFFF) == 0x7C0903A6) mtctr++;
        }
    }

    printf("code words=%zu blr=%zu mtctr=%zu bctr=%zu bctrl=%zu\n", insns, blr, mtctr, bctr, bctrl);

    if (argc > 3 && strcmp(argv[2], "--at") == 0)
    {
        size_t addr = strtoull(argv[3], nullptr, 16);
        int count = argc > 4 ? atoi(argv[4]) : 32;
        for (int k = 0; k < count; k++, addr += 4)
        {
            const auto* code = static_cast<const uint8_t*>(image.Find(addr));
            if (code == nullptr)
                break;
            ppc_insn insn{};
            ppc::Disassemble(code, addr, insn);
            printf("%08zX  %08X  %-8s %s\n", addr, be32(code), insn.opcode ? insn.opcode->name : "???", insn.op_str);
        }
        return 0;
    }

    if (argc > 2 && strcmp(argv[2], "--bctr") == 0)
    {
        int window = argc > 3 ? atoi(argv[3]) : 6;
        std::map<std::string, std::pair<size_t, size_t>> shapes; // shape -> (count, first address)
        for (const auto& section : image.sections)
        {
            if (!(section.flags & SectionFlags_Code))
                continue;

            for (uint32_t i = uint32_t(window) * 4; i + 4 <= section.size; i += 4)
            {
                if (be32(section.data + i) != 0x4E800420)
                    continue;

                std::string shape;
                for (int k = window; k >= 1; k--)
                {
                    ppc_insn insn{};
                    uint32_t off = i - k * 4;
                    ppc::Disassemble(section.data + off, section.base + off, insn);
                    shape += insn.opcode ? insn.opcode->name : "???";
                    shape += ' ';
                }
                auto& entry = shapes[shape];
                if (entry.first++ == 0)
                    entry.second = section.base + i;
            }
        }

        std::vector<std::pair<std::string, std::pair<size_t, size_t>>> sorted(shapes.begin(), shapes.end());
        std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
        for (auto& [shape, info] : sorted)
            printf("%6zu  e.g. %08zX  %s\n", info.first, info.second, shape.c_str());
        return 0;
    }

    if (argc > 2)
    {
        // Assemble from sections: image.data isn't populated for every module (e.g. DLLs).
        std::vector<uint8_t> flat(image.size, 0);
        for (const auto& section : image.sections)
        {
            size_t off = section.base - image.base;
            if (section.data != nullptr && off + section.size <= flat.size())
                memcpy(flat.data() + off, section.data, section.size);
        }
        std::ofstream out(argv[2], std::ios::binary);
        out.write(reinterpret_cast<const char*>(flat.data()), flat.size());
        printf("wrote %s\n", argv[2]);
    }
    return 0;
}
