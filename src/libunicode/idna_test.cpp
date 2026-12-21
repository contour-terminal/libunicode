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
#include <libunicode/idna.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace unicode;
using namespace std::string_view_literals;

namespace
{

/// The flags IdnaTestV2.txt is written for: every check on, Nontransitional.
constexpr auto ConformanceOptions = idna_options {
    .check_hyphens = Idna_Flag::On,
    .check_bidi = Idna_Flag::On,
    .check_joiners = Idna_Flag::On,
    .use_std3_ascii_rules = Idna_Flag::On,
    .verify_dns_length = Idna_Flag::On,
    .ignore_invalid_punycode = Idna_Flag::Off,
};

std::string to_lower(std::string_view text)
{
    auto result = std::string { text };
    std::transform(result.begin(), result.end(), result.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return result;
}

} // namespace

// {{{ mapping table
TEST_CASE("idna.mapping_table", "[idna]")
{
    CHECK(idna_mapping_of(U'a').status == Idna_Status::Valid);
    CHECK(idna_mapping_of(U'A').status == Idna_Status::Mapped);
    CHECK(idna_mapping_of(U'A').mapping == U"a");
    CHECK(idna_mapping_of(0x00AD).status == Idna_Status::Ignored);
    CHECK(idna_mapping_of(0x00DF).status == Idna_Status::Deviation); // sharp s
    CHECK(idna_mapping_of(0x00DF).mapping == U"ss");
    CHECK(idna_mapping_of(0x0080).status == Idna_Status::Disallowed);
    CHECK(idna_mapping_of(0x3002).mapping == U"."); // IDEOGRAPHIC FULL STOP
    CHECK(idna_mapping_of(0x10FFFF).status == Idna_Status::Disallowed);
    CHECK(idna_mapping_of(0x110000).status == Idna_Status::Disallowed);
}
// }}}

// {{{ Punycode
namespace
{
/// A sample string of RFC 3492, section 7.1.
struct punycode_sample
{
    std::string_view name;
    std::u32string_view decoded;
    std::string_view encoded;
};

// clang-format off
constexpr auto RfcSamples = std::array {
    punycode_sample { "A", U"\u0644\u064A\u0647\u0645\u0627\u0628\u062A\u0643\u0644\u0645\u0648\u0634\u0639\u0631\u0628\u064A\u061F", "egbpdaj6bu4bxfgehfvwxn" },
    punycode_sample { "B", U"\u4ED6\u4EEC\u4E3A\u4EC0\u4E48\u4E0D\u8BF4\u4E2D\u6587", "ihqwcrb4cv8a8dqg056pqjye" },
    punycode_sample { "C", U"\u4ED6\u5011\u7232\u4EC0\u9EBD\u4E0D\u8AAA\u4E2D\u6587", "ihqwctvzc91f659drss3x8bo0yb" },
    punycode_sample { "D", U"Pro\u010Dprost\u011Bnemluv\u00ED\u010Desky", "Proprostnemluvesky-uyb24dma41a" },
    punycode_sample { "E", U"\u05DC\u05DE\u05D4\u05D4\u05DD\u05E4\u05E9\u05D5\u05D8\u05DC\u05D0\u05DE\u05D3\u05D1\u05E8\u05D9\u05DD\u05E2\u05D1\u05E8\u05D9\u05EA", "4dbcagdahymbxekheh6e0a7fei0b" },
    punycode_sample { "F", U"\u092F\u0939\u0932\u094B\u0917\u0939\u093F\u0928\u094D\u0926\u0940\u0915\u094D\u092F\u094B\u0902\u0928\u0939\u0940\u0902\u092C\u094B\u0932\u0938\u0915\u0924\u0947\u0939\u0948\u0902", "i1baa7eci9glrd9b2ae1bj0hfcgg6iyaf8o0a1dig0cd" },
    punycode_sample { "G", U"\u306A\u305C\u307F\u3093\u306A\u65E5\u672C\u8A9E\u3092\u8A71\u3057\u3066\u304F\u308C\u306A\u3044\u306E\u304B", "n8jok5ay5dzabd5bym9f0cm5685rrjetr6pdxa" },
    punycode_sample { "H", U"\uC138\uACC4\uC758\uBAA8\uB4E0\uC0AC\uB78C\uB4E4\uC774\uD55C\uAD6D\uC5B4\uB97C\uC774\uD574\uD55C\uB2E4\uBA74\uC5BC\uB9C8\uB098\uC88B\uC744\uAE4C", "989aomsvi5e83db1d2a355cv1e0vak1dwrv93d5xbh15a0dt30a5jpsd879ccm6fea98c" },
    punycode_sample { "I", U"\u043F\u043E\u0447\u0435\u043C\u0443\u0436\u0435\u043E\u043D\u0438\u043D\u0435\u0433\u043E\u0432\u043E\u0440\u044F\u0442\u043F\u043E\u0440\u0443\u0441\u0441\u043A\u0438", "b1abfaaepdrnnbgefbaDotcwatmq2g4l" },
    punycode_sample { "J", U"Porqu\u00E9nopuedensimplementehablarenEspa\u00F1ol", "PorqunopuedensimplementehablarenEspaol-fmd56a" },
    punycode_sample { "K", U"T\u1EA1isaoh\u1ECDkh\u00F4ngth\u1EC3ch\u1EC9n\u00F3iti\u1EBFngVi\u1EC7t", "TisaohkhngthchnitingVit-kjcr8268qyxafd2f1b9g" },
    punycode_sample { "L", U"3\u5E74B\u7D44\u91D1\u516B\u5148\u751F", "3B-ww4c5e180e575a65lsy2b" },
    punycode_sample { "M", U"\u5B89\u5BA4\u5948\u7F8E\u6075-with-SUPER-MONKEYS", "-with-SUPER-MONKEYS-pc58ag80a8qai00g7n9n" },
    punycode_sample { "N", U"Hello-Another-Way-\u305D\u308C\u305E\u308C\u306E\u5834\u6240", "Hello-Another-Way--fc4qua05auwb3674vfr0b" },
    punycode_sample { "O", U"\u3072\u3068\u3064\u5C4B\u6839\u306E\u4E0B2", "2-u9tlzr9756bt3uc0v" },
    punycode_sample { "P", U"Maji\u3067Koi\u3059\u308B5\u79D2\u524D", "MajiKoi5-783gue6qz075azm5e" },
    punycode_sample { "Q", U"\u30D1\u30D5\u30A3\u30FCde\u30EB\u30F3\u30D0", "de-jg4avhby1noc0d" },
    punycode_sample { "R", U"\u305D\u306E\u30B9\u30D4\u30FC\u30C9\u3067", "d9juau41awczczp" },
    punycode_sample { "S", U"-> $1.00 <-", "-> $1.00 <--" },
};
// clang-format on
} // namespace

TEST_CASE("idna.punycode.rfc3492_samples", "[idna][punycode]")
{
    for (auto const& sample: RfcSamples)
    {
        INFO("sample (" << sample.name << ")");
        // The samples' upper-case digits are RFC 3492's optional mixed-case annotation; the encoder
        // writes lower-case digits and basic code points as they are.
        auto const encoded = punycode_encode(sample.decoded);
        REQUIRE(encoded.has_value());
        CHECK(to_lower(*encoded) == to_lower(sample.encoded));
        auto const decoded = punycode_decode(sample.encoded);
        REQUIRE(decoded.has_value());
        CHECK(*decoded == sample.decoded);
    }
}

TEST_CASE("idna.punycode.invalid_input", "[idna][punycode]")
{
    CHECK(punycode_decode("a\xC3\xA4-").error() == Punycode_Error::Invalid_Input); // non-basic before delimiter
    CHECK(punycode_decode("a-!").error() == Punycode_Error::Invalid_Input);        // not a digit
    CHECK(punycode_decode("a-b").error() == Punycode_Error::Invalid_Input);        // truncated integer
    CHECK(punycode_encode(std::u32string(1, char32_t { 0xD800 })).error() == Punycode_Error::Invalid_Input); // surrogate

    // RFC 3492, section 6.2: with the delimiter at position 0 decoding begins at the start, and '-'
    // is not a digit.
    CHECK(punycode_decode("-ls8h").error() == Punycode_Error::Invalid_Input);
    CHECK(punycode_decode("ls8h").has_value());
}

TEST_CASE("idna.punycode.overflow", "[idna][punycode]")
{
    // Every '9' is digit 35, never below a threshold, so the weight grows by up to 35 per digit
    // and outgrows 32 bits within a few digits.
    CHECK(punycode_decode("99999999999999999999").error() == Punycode_Error::Overflow);
    CHECK(punycode_decode("a-99999999999999999999").error() == Punycode_Error::Overflow);

    // (U+10FFFF - U+0081) * 4101 exceeds 2^32 - 1: the encoder's delta overflows.
    auto input = std::u32string(4100, U'\u0080');
    input.push_back(0x10FFFF);
    CHECK(punycode_encode(input).error() == Punycode_Error::Overflow);
}
// }}}

// {{{ ToASCII
TEST_CASE("idna.to_ascii.examples", "[idna]")
{
    CHECK(idna_to_ascii("b\u00FCcher.example"sv).value() == "xn--bcher-kva.example");
    CHECK(idna_to_ascii("B\u00FCcher.Example"sv).value() == "xn--bcher-kva.example");
    CHECK(idna_to_ascii("EXAMPLE.com"sv).value() == "example.com");
    CHECK(idna_to_ascii("fa\u00DF.de"sv).value() == "xn--fa-hia.de"); // Nontransitional keeps \u00DF
    CHECK(idna_to_ascii("xn--fa-hia.de"sv).value() == "xn--fa-hia.de");
    CHECK(idna_to_ascii("example\u3002com"sv).value() == "example.com");
    CHECK(idna_to_ascii(U"\u05D0\u05D1.example"sv).value() == "xn--4dbc.example");
}

TEST_CASE("idna.to_ascii.flags", "[idna]")
{
    // Hyphens in the third and fourth position: allowed unless CheckHyphens.
    CHECK(idna_to_ascii("r3---sn-abc.googlevideo.com"sv).value() == "r3---sn-abc.googlevideo.com");
    CHECK(idna_to_ascii("r3---sn-abc.googlevideo.com"sv, ConformanceOptions).error() == Idna_Error::Hyphen_At_Third_And_Fourth);
    CHECK(idna_to_ascii("-a.b"sv, idna_options { .check_hyphens = Idna_Flag::On }).error() == Idna_Error::Hyphen_At_Start_Or_End);

    // Underscore: allowed unless UseSTD3ASCIIRules.
    CHECK(idna_to_ascii("_dmarc.x"sv).value() == "_dmarc.x");
    CHECK(idna_to_ascii("_dmarc.x"sv, ConformanceOptions).error() == Idna_Error::Not_Std3_Ascii);

    // VerifyDnsLength.
    auto const dns = idna_options { .verify_dns_length = Idna_Flag::On };
    CHECK(idna_to_ascii("a..b"sv).value() == "a..b");
    CHECK(idna_to_ascii("a..b"sv, dns).error() == Idna_Error::Empty_Label);
    CHECK(idna_to_ascii("example.com."sv).value() == "example.com.");
    CHECK(idna_to_ascii("example.com."sv, dns).error() == Idna_Error::Empty_Label); // the root label
    CHECK(idna_to_ascii(std::string(64, 'a'), dns).error() == Idna_Error::Label_Too_Long);
    CHECK(idna_to_ascii(std::string(63, 'a'), dns).has_value());
    auto const longName =
        std::string(63, 'a') + "." + std::string(63, 'b') + "." + std::string(63, 'c') + "." + std::string(62, 'd'); // 254 bytes
    CHECK(idna_to_ascii(longName, dns).error() == Idna_Error::Domain_Name_Too_Long);
    CHECK(idna_to_ascii(longName).has_value());

    // CheckJoiners: a ZWJ not after a virama.
    CHECK(idna_to_ascii(U"a\u200Db"sv).error() == Idna_Error::Context_J);
    CHECK(idna_to_ascii(U"a\u200Db"sv, idna_options { .check_joiners = Idna_Flag::Off }).has_value());
    CHECK(idna_to_ascii(U"\u0915\u094D\u200D\u0937"sv).has_value()); // ZWJ after DEVANAGARI SIGN VIRAMA

    // CheckBidi: B1, a Bidi domain name whose other label begins with a digit.
    CHECK(idna_to_ascii(U"0a.\u05D0"sv).error() == Idna_Error::Bidi_Rule);
    CHECK(idna_to_ascii(U"0a.\u05D0"sv, idna_options { .check_bidi = Idna_Flag::Off }).has_value());

    // V4: an "xn--" label decoding to one that begins with "xn--" again.
    auto const nested = punycode_encode(U"xn--\u00E4"sv);
    REQUIRE(nested.has_value());
    CHECK(idna_to_ascii("xn--" + *nested).error() == Idna_Error::Ace_Prefix);

    // V6, V7.
    CHECK(idna_to_ascii(U"\u0301a"sv).error() == Idna_Error::Leading_Combining_Mark);
    CHECK(idna_to_ascii(U"a\u0080"sv).error() == Idna_Error::Disallowed_Code_Point);
}

TEST_CASE("idna.to_ascii.ignored_only_is_not_an_empty_success", "[idna]")
{
    for (auto const name: { U"\u00AD"sv, U"\uFE0F"sv, U"\u00AD\uFE0F"sv, U""sv })
    {
        CHECK(idna_to_ascii(name).error() == Idna_Error::Empty_Domain_Name);
        CHECK(idna_to_ascii(name, ConformanceOptions).error() == Idna_Error::Empty_Domain_Name);
        CHECK(idna_process(name).error() == Idna_Error::Empty_Domain_Name);
    }
    CHECK(idna_to_ascii("\xC2\xAD"sv).error() == Idna_Error::Empty_Domain_Name);
}

TEST_CASE("idna.to_ascii.punycode_labels", "[idna]")
{
    CHECK(idna_to_ascii("xn---ls8h"sv).error() == Idna_Error::Invalid_Punycode); // delimiter at position 0
    CHECK(idna_to_ascii("xn--ls8h"sv).value() == "xn--ls8h");                    // U+1F4A9
    CHECK(idna_to_ascii("xn--"sv).error() == Idna_Error::Invalid_Punycode);      // decodes to nothing
    CHECK(idna_to_ascii("xn--abc-"sv).error() == Idna_Error::Invalid_Punycode);  // decodes to ASCII

    // IgnoreInvalidPunycode: an undecodable label is passed through.
    auto const lenient = idna_options { .ignore_invalid_punycode = Idna_Flag::On };
    CHECK(idna_to_ascii("xn--a-!.com"sv).error() == Idna_Error::Invalid_Punycode);
    CHECK(idna_to_ascii("xn--a-!.com"sv, lenient).value() == "xn--a-!.com");

    // V1: a Punycode label that is not NFC ("e" + COMBINING ACUTE ACCENT, not U+00E9).
    auto const notNfc = punycode_encode(U"e\u0301"sv);
    REQUIRE(notNfc.has_value());
    CHECK(idna_to_ascii("xn--" + *notNfc).error() == Idna_Error::Not_Nfc);
}

TEST_CASE("idna.to_ascii.v5_label_separator_cannot_be_decoded", "[idna]")
{
    // Punycode copies ASCII literally, so the '.' of an encoded "\u00E4.b" stays in the encoded label,
    // where processing splits it before anything is decoded. V5 cannot fail (see idna_process()).
    auto const encoded = punycode_encode(U"\u00E4.b"sv);
    REQUIRE(encoded.has_value());
    CHECK(encoded->find('.') != std::string::npos);
    CHECK(idna_to_ascii("xn--" + *encoded).error() != Idna_Error::Label_Separator);
}

TEST_CASE("idna.to_ascii.bounds", "[idna]")
{
    CHECK(idna_to_ascii("\xC0\x80"sv).error() == Idna_Error::Invalid_Utf8);     // overlong NUL
    CHECK(idna_to_ascii("\xED\xA0\x80"sv).error() == Idna_Error::Invalid_Utf8); // surrogate
    CHECK(idna_to_ascii("\xE2\x82"sv).error() == Idna_Error::Invalid_Utf8);     // truncated

    auto const label = std::string(std::size_t { 300 } * 1024, 'a');

    // The default bound refuses before decoding anything.
    CHECK(idna_to_ascii(label).error() == Idna_Error::Input_Too_Long);

    // With the input bound lifted, the label bound refuses it, before Punycode's quadratic cost.
    // (Asserted by the error code only: a wall-clock bound is flaky on slow or loaded CI runners.)
    auto const lifted = idna_options { .max_input_length = 1 << 20 };
    CHECK(idna_to_ascii(label, lifted).error() == Idna_Error::Input_Too_Long);
    CHECK(idna_to_ascii("xn--" + label, lifted).error() == Idna_Error::Input_Too_Long);
    auto nonAscii = std::u32string(std::size_t { 300 } * 1024, U'\u00E4');
    CHECK(idna_to_ascii(nonAscii, lifted).error() == Idna_Error::Input_Too_Long);

    CHECK(idna_to_ascii(std::u32string(1024, U'\u00E4')).has_value());
    CHECK(idna_to_ascii(std::u32string(1025, U'\u00E4')).error() == Idna_Error::Input_Too_Long);
}
// }}}

// {{{ IdnaTestV2.txt
namespace
{
std::string_view trimmed(std::string_view text)
{
    auto const first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

/// One row of IdnaTestV2.txt, its blank columns resolved as the file's header says.
struct idna_test_row
{
    std::size_t line;
    std::u32string source;
    std::string to_ascii_n;
    std::vector<std::string> statuses; ///< The toAsciiN status codes, e.g. "V2"; empty: no error.
};

/// Splits a status column such as "[V2, V3]" into its codes. "" and "[]" have none.
std::vector<std::string> parse_statuses(std::string_view column)
{
    auto codes = std::vector<std::string> {};
    if (column.starts_with('['))
        column.remove_prefix(1);
    if (column.ends_with(']'))
        column.remove_suffix(1);
    while (!column.empty())
    {
        auto const pos = column.find(',');
        auto const code = trimmed(column.substr(0, pos));
        if (!code.empty())
            codes.emplace_back(code);
        if (pos == std::string_view::npos)
            break;
        column.remove_prefix(pos + 1);
    }
    return codes;
}

std::u32string unescape(std::string_view column)
{
    if (column == "\"\"")
        return {};
    auto out = std::u32string {};
    auto const parseHex = [](std::string_view digits) {
        auto value = uint32_t { 0 };
        auto const [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
        REQUIRE(ec == std::errc {});
        REQUIRE(end == digits.data() + digits.size());
        return static_cast<char32_t>(value);
    };
    while (!column.empty())
    {
        if (column.starts_with("\\u") && column.size() >= 6)
        {
            out.push_back(parseHex(column.substr(2, 4)));
            column.remove_prefix(6);
        }
        else if (column.starts_with("\\x{"))
        {
            auto const close = column.find('}');
            REQUIRE(close != std::string_view::npos);
            out.push_back(parseHex(column.substr(3, close - 3)));
            column.remove_prefix(close + 1);
        }
        else
        {
            // UTF-8 to code points; the file is well-formed apart from its escapes.
            auto const lead = static_cast<unsigned char>(column.front());
            auto const length = lead < 0x80 ? 1u : lead < 0xE0 ? 2u : lead < 0xF0 ? 3u : 4u;
            auto codepoint = static_cast<char32_t>(length == 1 ? lead : lead & (0x7Fu >> length));
            for (auto const byte: column.substr(1, length - 1))
                codepoint = (codepoint << 6) | (static_cast<unsigned char>(byte) & 0x3Fu);
            out.push_back(codepoint);
            column.remove_prefix(length);
        }
    }
    return out;
}

std::string to_utf8_ascii(std::u32string_view text)
{
    auto result = std::string {};
    for (auto const c: text)
        result.push_back(static_cast<char>(c)); // only compared against ASCII results
    return result;
}

std::vector<idna_test_row> read_idna_test(std::string const& path)
{
    auto file = std::ifstream { path, std::ios::binary };
    REQUIRE(file.is_open());
    auto rows = std::vector<idna_test_row> {};
    auto line = std::string {};
    auto number = std::size_t { 0 };
    while (std::getline(file, line))
    {
        ++number;
        auto const data = std::string_view { line }.substr(0, line.find('#'));
        if (trimmed(data).empty())
            continue;
        auto columns = std::vector<std::string_view> {};
        auto rest = data;
        while (true)
        {
            auto const pos = rest.find(';');
            columns.push_back(trimmed(rest.substr(0, pos)));
            if (pos == std::string_view::npos)
                break;
            rest.remove_prefix(pos + 1);
        }
        REQUIRE(columns.size() >= 7);
        // Column 2 blank: the source; 3 blank: no error; 4 blank: column 2; 5 blank: column 3.
        auto const source = unescape(columns[0]);
        auto const toUnicode = columns[1].empty() ? source : unescape(columns[1]);
        auto const toUnicodeStatus = columns[2];
        auto const toAsciiN = columns[3].empty() ? toUnicode : unescape(columns[3]);
        auto const toAsciiNStatus = columns[4].empty() ? toUnicodeStatus : columns[4];
        rows.push_back({ number, source, to_utf8_ascii(toAsciiN), parse_statuses(toAsciiNStatus) });
    }
    return rows;
}

/// Whether the row expects an error once the status codes of the flags that are off are removed.
bool expects_error(idna_test_row const& row, std::span<std::string_view const> ignoredStatuses)
{
    return std::ranges::any_of(
        row.statuses, [&](std::string const& code) { return std::ranges::find(ignoredStatuses, code) == ignoredStatuses.end(); });
}

/// Runs idna_to_ascii() over every row with `options`, ignoring `ignoredStatuses` as the file's
/// header prescribes for the flags that are off, and reports the first disagreements.
/// @return The number of rows that disagree.
std::size_t run_conformance(std::vector<idna_test_row> const& rows,
                            idna_options const& options,
                            std::span<std::string_view const> ignoredStatuses)
{
    auto failures = std::size_t { 0 };
    auto errors = std::size_t { 0 };
    for (auto const& row: rows)
    {
        auto const isError = expects_error(row, ignoredStatuses);
        auto const result = idna_to_ascii(std::u32string_view { row.source }, options);
        errors += isError ? 1 : 0;
        // "Implementations need only record that there is an error." An empty result is refused
        // whatever VerifyDnsLength says (see idna_to_ascii()), so that counts as agreeing too.
        auto const agrees = isError              ? !result.has_value()
                            : result.has_value() ? *result == row.to_ascii_n
                                                 : row.to_ascii_n.empty() && result.error() == Idna_Error::Empty_Domain_Name;
        if (!agrees && ++failures <= 20)
            UNSCOPED_INFO("line " << row.line << ": got "
                                  << (result.has_value() ? *result : "error " + std::to_string(int(result.error())))
                                  << ", expected " << (isError ? std::string { "an error" } : row.to_ascii_n));
    }
    UNSCOPED_INFO(rows.size() << " rows, " << errors << " of them errors");
    return failures;
}

/// The path of IdnaTestV2.txt, or empty when it was not downloaded at configure time.
std::string idna_test_path()
{
    return std::string { LIBUNICODE_IDNA_TEST_FILE };
}
} // namespace

TEST_CASE("idna.conformance.IdnaTestV2", "[idna][conformance]")
{
    auto const path = idna_test_path();
    if (path.empty())
    {
        SKIP("IdnaTestV2.txt was not downloaded at configure time (no network?); conformance test skipped.");
    }

    auto const rows = read_idna_test(path);
    REQUIRE(rows.size() > 6000);
    CHECK(run_conformance(rows, ConformanceOptions, {}) == 0);
}

TEST_CASE("idna.conformance.IdnaTestV2.default_options", "[idna][conformance]")
{
    auto const path = idna_test_path();
    if (path.empty())
    {
        SKIP("IdnaTestV2.txt was not downloaded at configure time (no network?); conformance test skipped.");
    }

    // The defaults turn VerifyDnsLength, CheckHyphens and UseSTD3ASCIIRules off; the file's header
    // says to ignore their status codes then. CheckJoiners and CheckBidi stay on.
    constexpr auto Ignored = std::array { "A4_1"sv, "A4_2"sv, "V2"sv, "V3"sv, "U1"sv };
    auto const rows = read_idna_test(path);
    REQUIRE(rows.size() > 6000);

    // The pass must differ from the strict one: some rows expect an error only under the flags.
    auto const relaxed = std::ranges::count_if(
        rows, [&](idna_test_row const& row) { return !row.statuses.empty() && !expects_error(row, Ignored); });
    CHECK(relaxed > 0);

    CHECK(run_conformance(rows, idna_options {}, Ignored) == 0);
}
// }}}
