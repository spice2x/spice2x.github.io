#include "sigscan.h"

#include <cstring>
#include <format>
#include <fstream>
#include <sstream>
#include <vector>

#include "util/logging.h"
#include "util/memutils.h"
#include "util/utils.h"

static intptr_t find_pattern(sigscan::CodeSection data, intptr_t base, const uint8_t *pattern,
        const char *mask, intptr_t offset, intptr_t usage)
{

    // build pattern
    std::vector<std::pair<uint8_t, bool>> pattern_vector;
    size_t mask_size = strlen(mask);
    for (size_t i = 0; i < mask_size; i++) {
        pattern_vector.emplace_back(pattern[i], mask[i] == 'X');
    }

    // the scan loop
    auto data_begin = data.begin();
    auto cur_usage = 0;
    while (true) {

        // search for the pattern
        auto search_result = std::search(data_begin, data.end(), pattern_vector.begin(), pattern_vector.end(),
                               [&](uint8_t c, std::pair<uint8_t, bool> pat) {
                                   return (!pat.second) || c == pat.first;
                               });

        // check for a match
        if (search_result != data.end()) {

            // return the result if we hit the usage count
            if (cur_usage == usage) {
                return (std::distance(data.begin(), search_result) + base) + offset;
            }

            // increment the found count
            ++cur_usage;
            data_begin = ++search_result;
        } else {
            break;
        }
    }

    return 0;
}

intptr_t find_pattern(std::vector<uint8_t> &data, intptr_t base, const uint8_t *pattern,
        const char *mask, intptr_t offset, intptr_t usage) {
    return find_pattern(sigscan::CodeSection(data), base, pattern, mask, offset, usage);
}

sigscan::CodeSection sigscan::code_section(HMODULE module) {
    if (!module) {
        log_warning("sigscan", "cannot read code section without a module");
        return {};
    }
    const auto image = reinterpret_cast<const uint8_t *>(module);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + dos->e_lfanew);
    const auto *section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (std::memcmp(section->Name, ".text", sizeof(".text")) == 0) {
            const auto size = std::min(section->Misc.VirtualSize, section->SizeOfRawData);
            return { image + section->VirtualAddress, size };
        }
    }
    return {};
}

static bool parse_signature(std::string hex, uint8_t *bytes, std::string &mask) {
    if (hex.size() % 2 || hex.find('\0') != std::string::npos) {
        return false;
    }
    mask.assign(hex.size() / 2, 'X');
    for (size_t i = 0; i < mask.size(); ++i) {
        if (hex[2 * i] == '?' && hex[2 * i + 1] == '?') {
            mask[i] = '?';
            hex[2 * i] = hex[2 * i + 1] = '0';
        }
    }
    return hex2bin(hex.c_str(), bytes);
}

intptr_t sigscan::find_unique(CodeSection code, const std::string &signature) {
    std::vector<uint8_t> pattern(signature.size() / 2);
    std::string mask;
    if (pattern.empty() || !parse_signature(signature, pattern.data(), mask)) {
        log_warning("sigscan", "invalid signature: {}", signature);
        return 0;
    }

    const auto base = reinterpret_cast<intptr_t>(code.data());
    const auto match = find_pattern(code, base, pattern.data(), mask.c_str(), 0, 0);
    if (!match) {
        return 0;
    }

    // continue one byte past the match to catch overlapping signatures too
    const auto remaining = code.subspan(match - base + 1);
    if (find_pattern(remaining, match + 1, pattern.data(), mask.c_str(), 0, 0)) {
        log_warning("sigscan", "ambiguous signature: {}", signature);
        return 0;
    }
    return match;
}

#ifdef SPICE64
intptr_t sigscan::find_unique_function(CodeSection code, const std::string &signature) {
    const auto match = find_unique(code, signature);
    if (!match) {
        return 0;
    }

    DWORD64 image_base = 0;
    const auto function = RtlLookupFunctionEntry(match, &image_base, nullptr);
    if (!function) {
        log_warning("sigscan", "no runtime function for signature: {}", signature);
        return 0;
    }

    const auto entry = image_base + function->BeginAddress;
    const auto function_end = image_base + function->EndAddress;
    const auto match_end = static_cast<uintptr_t>(match) + signature.size() / 2;
    if (entry < reinterpret_cast<uintptr_t>(code.data()) || match_end > function_end) {
        log_warning("sigscan", "signature crosses a function or section boundary: {}", signature);
        return 0;
    }
    return static_cast<intptr_t>(entry);
}
#endif

intptr_t sigscan::find_unique_call(CodeSection code, const std::string &before, const std::string &after) {
    if (before.size() % 2 || after.size() % 2) {
        log_warning("sigscan", "call signatures must contain whole bytes");
        return 0;
    }
    const auto match = find_unique(code, before + "E8????????" + after);
    if (!match) {
        return 0;
    }

    // skip the prefix and E8 opcode to read the signed displacement
    const auto base = reinterpret_cast<intptr_t>(code.data());
    const auto call_offset = static_cast<size_t>(match - base) + before.size() / 2;
    const auto operand_offset = call_offset + 1;
    int32_t displacement;
    std::memcpy(&displacement, code.data() + operand_offset, sizeof(displacement));

    // rel32 is relative to the instruction following the call
    const auto next_instruction = static_cast<int64_t>(operand_offset + sizeof(displacement));
    const auto target = next_instruction + displacement;
    if (target < 0 || static_cast<uint64_t>(target) >= code.size()) {
        log_warning("sigscan", "call target outside code section");
        return 0;
    }
    return reinterpret_cast<intptr_t>(code.data() + target);
}

intptr_t find_pattern(HMODULE module, const uint8_t *pattern, const char *mask,
        intptr_t offset, intptr_t result_usage)
{
    // get module information
    MODULEINFO module_info {};
    if (!GetModuleInformation(GetCurrentProcess(), module, &module_info, sizeof(module_info))) {
        return 0;
    }

    auto size = static_cast<size_t>(module_info.SizeOfImage);

    try {

        // copy data
        std::vector<uint8_t> data(size);
        memcpy(data.data(), module_info.lpBaseOfDll, size);

        // find pattern
        return find_pattern(
                data,
                reinterpret_cast<intptr_t>(module_info.lpBaseOfDll),
                pattern,
                mask,
                offset,
                result_usage);
    } catch (const std::bad_alloc &e) {
        log_warning("sigscan", "failed to allocate buffer of size {} for image data", size);
        return false;
    }
}

intptr_t find_pattern(HMODULE module, const std::string &pattern, const char *mask,
        intptr_t offset, intptr_t result_usage)
{
    std::string pattern_str(pattern);
    auto pattern_bin = std::make_unique<uint8_t[]>(pattern.length() / 2);
    if (!hex2bin(pattern_str.c_str(), pattern_bin.get())) {
        log_warning("sigscan", "hex2bin failed");
        return false;
    }

    return find_pattern(module, pattern_bin.get(), mask, offset, result_usage);
}

///

intptr_t find_pattern_from(std::vector<uint8_t> &data, intptr_t base, const uint8_t *pattern,
        const char *mask, intptr_t offset, intptr_t usage, intptr_t start_from)
{

    // build pattern
    std::vector<std::pair<uint8_t, bool>> pattern_vector;
    size_t mask_size = strlen(mask);
    for (size_t i = 0; i < mask_size; i++) {
        pattern_vector.emplace_back(pattern[i], mask[i] == 'X');
    }

    // the scan loop
    auto data_begin = data.begin();
    std::advance(data_begin, start_from);
    auto cur_usage = 0;
    while (true) {

        // search for the pattern
        auto search_result = std::search(data_begin, data.end(), pattern_vector.begin(), pattern_vector.end(),
                               [&](uint8_t c, std::pair<uint8_t, bool> pat) {
                                   return (!pat.second) || c == pat.first;
                               });

        // check for a match
        if (search_result != data.end()) {

            // return the result if we hit the usage count
            if (cur_usage == usage) {
                return (std::distance(data.begin(), search_result) + base) + offset;
            }

            // increment the found count
            ++cur_usage;
            data_begin = ++search_result;
        } else {
            break;
        }
    }

    return 0;
}

intptr_t find_pattern_from(HMODULE module, const uint8_t *pattern, const char *mask,
        intptr_t offset, intptr_t result_usage, intptr_t start_from)
{
    // get module information
    MODULEINFO module_info {};
    if (!GetModuleInformation(GetCurrentProcess(), module, &module_info, sizeof(module_info))) {
        return 0;
    }

    auto size = static_cast<size_t>(module_info.SizeOfImage);

    try {

        // copy data
        std::vector<uint8_t> data(size);
        memcpy(data.data(), module_info.lpBaseOfDll, size);

        // find pattern
        return find_pattern_from(
                data,
                reinterpret_cast<intptr_t>(module_info.lpBaseOfDll),
                pattern,
                mask,
                offset,
                result_usage,
                start_from);
    } catch (const std::bad_alloc &e) {
        log_warning("sigscan", "failed to allocate buffer of size {} for image data", size);
        return false;
    }
}

intptr_t find_pattern_from(HMODULE module, const std::string &pattern, const char *mask,
        intptr_t offset, intptr_t result_usage, intptr_t start_from)
{
    std::string pattern_str(pattern);
    auto pattern_bin = std::make_unique<uint8_t[]>(pattern.length() / 2);
    if (!hex2bin(pattern_str.c_str(), pattern_bin.get())) {
        log_warning("sigscan", "hex2bin failed");
        return false;
    }

    return find_pattern_from(module, pattern_bin.get(), mask, offset, result_usage, start_from);
}


intptr_t replace_pattern(HMODULE module, const uint8_t *pattern, const char *mask, intptr_t offset,
        intptr_t usage, const uint8_t *replace_data, const char *replace_mask)
{

    // find result
    auto result = find_pattern(module, pattern, mask, offset, usage);

    // check result
    if (!result) {
        return 0;
    }

    // unprotect memory
    auto replace_mask_len = strlen(replace_mask);
    memutils::VProtectGuard guard((void *) result, replace_mask_len);

    // replace data
    for (size_t i = 0; i < replace_mask_len; i++) {
        if (replace_mask[i] == 'X') {
            *((unsigned char *) (result + i)) = replace_data[i];
        }
    }

    // success
    return result;
}

intptr_t replace_pattern(HMODULE module, const std::string &signature,
        const std::string &replacement, intptr_t offset, intptr_t usage)
{
    auto pattern_bin = std::make_unique<uint8_t[]>(signature.length() / 2);
    std::string signature_mask;
    if (!parse_signature(signature, pattern_bin.get(), signature_mask)) {
        return 0;
    }

    auto replace_data_bin = std::make_unique<uint8_t[]>(replacement.length() / 2);
    std::string replace_mask;
    if (!parse_signature(replacement, replace_data_bin.get(), replace_mask)) {
        return 0;
    }

    // do the replacement
    return replace_pattern(
            module,
            pattern_bin.get(),
            signature_mask.c_str(),
            offset,
            usage,
            replace_data_bin.get(),
            replace_mask.c_str()
    );
}

bool get_pe_identifier(const std::filesystem::path& dll_path, uint32_t* time_date_stamp, uint32_t* address_of_entry_point) {
    std::ifstream file(dll_path, std::ios::binary);
    if (!file) {
        log_warning("sigscan", "Failed to open file: {}", dll_path);
        return false;
    }

    // read the DOS header
    IMAGE_DOS_HEADER dos_header;
    file.read(reinterpret_cast<char*>(&dos_header), sizeof(dos_header));
    if (dos_header.e_magic != IMAGE_DOS_SIGNATURE) {
        log_warning("sigscan", "Invalid DOS signature: {}", dll_path);
        return false;
    }

    // move to the NT headers
    file.seekg(dos_header.e_lfanew);

    // read the NT headers
    IMAGE_NT_HEADERS nt_headers;
    file.read(reinterpret_cast<char*>(&nt_headers), sizeof(nt_headers));
    if (nt_headers.Signature != IMAGE_NT_SIGNATURE) {
        log_warning("sigscan", "Invalid NT signature: {}", dll_path);
        return false;
    }

    // get the TimeDateStamp and AddressOfEntryPoint from the file header
    *time_date_stamp = nt_headers.FileHeader.TimeDateStamp;
    *address_of_entry_point = nt_headers.OptionalHeader.AddressOfEntryPoint;

    return true;
}
