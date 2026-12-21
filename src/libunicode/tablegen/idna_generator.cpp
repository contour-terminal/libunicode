/**
 * This file is part of the "libunicode" project
 *   Copyright (c) 2026 Christian Parpart <christian@parpart.family>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "idna_generator.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tablegen
{

namespace
{
    constexpr char32_t LastCodepoint = 0x10FFFF;

    /// The statuses of IdnaMappingTable.txt, in the order of unicode::Idna_Status.
    ///
    /// Since Unicode 16.0 the file has no disallowed_STD3_valid / disallowed_STD3_mapped rows:
    /// UseSTD3ASCIIRules is a validity criterion now (UTS #46, section 4.1.1). A file that still
    /// has them, or any other status, is refused rather than guessed at.
    constexpr auto StatusNames = std::array<std::string_view, 5> { "valid", "ignored", "mapped", "deviation", "disallowed" };

    /// One line of the file: a code point range, its status index and its mapping.
    struct IdnaRow
    {
        char32_t first {};
        char32_t last {};
        uint8_t status {};
        std::u32string mapping;
    };

    auto trim(std::string_view s) -> std::string_view
    {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
            s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
            s.remove_suffix(1);
        return s;
    }

    auto parseHex(std::string_view s) -> char32_t
    {
        s = trim(s);
        auto value = uint32_t { 0 };
        auto const [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value, 16);
        if (ec != std::errc {} || end != s.data() + s.size() || value > LastCodepoint)
            throw std::runtime_error(std::format("IdnaMappingTable.txt: invalid code point '{}'", s));
        return static_cast<char32_t>(value);
    }

    auto splitFields(std::string_view line) -> std::vector<std::string_view>
    {
        auto fields = std::vector<std::string_view> {};
        while (true)
        {
            auto const pos = line.find(';');
            fields.push_back(trim(line.substr(0, pos)));
            if (pos == std::string_view::npos)
                break;
            line.remove_prefix(pos + 1);
        }
        return fields;
    }

    auto parseRows(std::string const& path) -> std::vector<IdnaRow>
    {
        auto file = std::ifstream(path);
        if (!file.is_open())
            throw std::runtime_error("Failed to open file: " + path);

        auto rows = std::vector<IdnaRow> {};
        auto line = std::string {};
        auto expectedFirst = char32_t { 0 };
        while (std::getline(file, line))
        {
            auto data = std::string_view(line);
            data = trim(data.substr(0, data.find('#')));
            if (data.empty())
                continue;

            auto const fields = splitFields(data);
            if (fields.size() < 2)
                throw std::runtime_error("IdnaMappingTable.txt: malformed line: " + line);

            auto row = IdnaRow {};
            if (auto const dots = fields[0].find(".."); dots != std::string_view::npos)
            {
                row.first = parseHex(fields[0].substr(0, dots));
                row.last = parseHex(fields[0].substr(dots + 2));
            }
            else
                row.first = row.last = parseHex(fields[0]);

            auto status = StatusNames.size();
            for (size_t i = 0; i < StatusNames.size(); ++i)
                if (StatusNames[i] == fields[1])
                    status = i;
            if (status == StatusNames.size())
                throw std::runtime_error(std::format("IdnaMappingTable.txt: unknown status '{}'", fields[1]));
            row.status = static_cast<uint8_t>(status);

            if (fields.size() > 2)
            {
                auto mapping = fields[2];
                while (!(mapping = trim(mapping)).empty())
                {
                    auto const end = mapping.find(' ');
                    row.mapping.push_back(parseHex(mapping.substr(0, end)));
                    mapping.remove_prefix(end == std::string_view::npos ? mapping.size() : end);
                }
            }

            // The lookup finds a code point's row by binary search over the rows' first code
            // points, which needs every code point covered exactly once, in order.
            if (row.first != expectedFirst || row.last < row.first)
                throw std::runtime_error(std::format("IdnaMappingTable.txt: gap or overlap at U+{:04X}", unsigned(row.first)));
            expectedFirst = row.last + 1;
            rows.push_back(std::move(row));
        }
        if (expectedFirst != LastCodepoint + 1)
            throw std::runtime_error("IdnaMappingTable.txt: does not cover every code point");
        return rows;
    }

} // namespace

void generateIdnaFiles(std::string const& mappingTablePath, std::string const& outputDir, std::string const& namespaceName)
{
    auto const rows = parseRows(mappingTablePath);

    // A mapping replaces one code point; a range with a mapping is split into one run per code
    // point. Neighbouring runs of the same status without a mapping are merged: the file splits
    // them by their IDNA2008 status (NV8, XV8), which UTS #46 processing does not use.
    struct Run
    {
        char32_t first;
        uint8_t status;
        uint16_t mappingOffset;
        uint8_t mappingLength;
    };
    auto runs = std::vector<Run> {};
    auto pool = std::u32string {};
    auto poolOffsets = std::map<std::u32string, uint16_t> {};

    for (auto const& row: rows)
    {
        if (row.mapping.empty())
        {
            if (runs.empty() || runs.back().status != row.status || runs.back().mappingLength != 0)
                runs.push_back({ row.first, row.status, 0, 0 });
            continue;
        }
        if (row.mapping.size() > std::numeric_limits<uint8_t>::max())
            throw std::runtime_error("IdnaMappingTable.txt: mapping too long");
        auto [it, inserted] = poolOffsets.try_emplace(row.mapping, static_cast<uint16_t>(pool.size()));
        if (inserted)
        {
            if (pool.size() + row.mapping.size() > std::numeric_limits<uint16_t>::max())
                throw std::runtime_error("IdnaMappingTable.txt: mapping pool exceeds 16-bit offsets");
            pool += row.mapping;
        }
        for (auto cp = row.first; cp <= row.last; ++cp)
            runs.push_back({ cp, row.status, it->second, static_cast<uint8_t>(row.mapping.size()) });
    }

    auto const disclaimer = std::string("// This file was auto-generated by unicode_tablegen from IdnaMappingTable.txt.\n");

    auto header = std::ofstream(outputDir + "/idna_mapping_data.h", std::ios::binary);
    header << disclaimer;
    header << "#pragma once\n\n";
    header << "#include <libunicode/idna.h>\n\n";
    header << "#include <array>\n";
    header << "#include <cstdint>\n\n";
    header << "namespace " << namespaceName << "\n{\n\n";
    header << "/// A run of code points of one IDNA status and mapping. It begins at `first` and ends where the\n";
    header << "/// next run begins. The mapping, where the status has one, is `mapping_length` code points of\n";
    header << "/// idna_mapping_pool from `mapping_offset`.\n";
    header << "struct idna_run\n{\n";
    header << "    char32_t first;\n";
    header << "    unicode::Idna_Status status;\n";
    header << "    uint8_t mapping_length;\n";
    header << "    uint16_t mapping_offset;\n";
    header << "};\n\n";
    header << std::format("extern std::array<idna_run, {}> const idna_runs;\n", runs.size());
    header << std::format("extern std::array<char32_t, {}> const idna_mapping_pool;\n\n", pool.size());
    header << "} // end namespace " << namespaceName << "\n";

    constexpr auto StatusEnumerators =
        std::array<std::string_view, 5> { "Valid", "Ignored", "Mapped", "Deviation", "Disallowed" };

    auto impl = std::ofstream(outputDir + "/idna_mapping_data.cpp", std::ios::binary);
    impl << disclaimer;
    impl << "#include <libunicode/idna_mapping_data.h>\n\n";
    impl << "namespace " << namespaceName << "\n{\n\n";
    impl << "using unicode::Idna_Status;\n\n";
    impl << std::format("std::array<idna_run, {}> const idna_runs {{{{\n", runs.size());
    for (auto const& run: runs)
        impl << std::format("    {{ 0x{:05X}, Idna_Status::{}, {}, {} }},\n",
                            unsigned(run.first),
                            StatusEnumerators[run.status],
                            unsigned(run.mappingLength),
                            unsigned(run.mappingOffset));
    impl << "}};\n\n";
    impl << std::format("std::array<char32_t, {}> const idna_mapping_pool {{{{", pool.size());
    for (size_t i = 0; i < pool.size(); ++i)
        impl << (i % 12 == 0 ? "\n    " : " ") << std::format("0x{:05X},", unsigned(pool[i]));
    impl << "\n}};\n\n";
    impl << "} // end namespace " << namespaceName << "\n";
}

} // namespace tablegen
