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
#include <libunicode/codepoint_properties.h>
#include <libunicode/idna.h>
#include <libunicode/idna_mapping_data.h>
#include <libunicode/normalization.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace unicode
{

// ============================================================================
// Mapping table
// ============================================================================

idna_mapping idna_mapping_of(char32_t codepoint) noexcept
{
    using precompiled::idna_mapping_pool;
    using precompiled::idna_runs;

    if (codepoint > 0x10FFFF)
        return {};

    // The runs cover every code point in order; the one holding `codepoint` is the last that
    // begins at or before it. The first run begins at U+0000, so there always is one.
    auto const next =
        std::upper_bound(idna_runs.begin(), idna_runs.end(), codepoint, [](char32_t cp, precompiled::idna_run const& run) {
            return cp < run.first;
        });
    auto const& run = *std::prev(next);
    return idna_mapping {
        run.status,
        std::u32string_view { idna_mapping_pool.data() + run.mapping_offset, run.mapping_length },
    };
}

// ============================================================================
// Punycode
// ============================================================================

namespace
{
    namespace punycode
    {
        // The parameters of Punycode for IDNA (RFC 3492, section 5).
        constexpr uint32_t Base = 36;
        constexpr uint32_t Tmin = 1;
        constexpr uint32_t Tmax = 26;
        constexpr uint32_t Skew = 38;
        constexpr uint32_t Damp = 700;
        constexpr uint32_t InitialBias = 72;
        constexpr uint32_t InitialN = 0x80;
        constexpr char Delimiter = '-';
        constexpr uint32_t MaxInt = std::numeric_limits<uint32_t>::max();

        /// Digits 0..25 are spelled 'a'..'z', 26..35 are '0'..'9'.
        constexpr uint32_t LetterDigits = 26;

        [[nodiscard]] constexpr bool is_scalar_value(char32_t codepoint) noexcept
        {
            return codepoint <= 0x10FFFF && (codepoint < 0xD800 || codepoint > 0xDFFF);
        }

        /// The threshold t for the digit at position k (RFC 3492, section 6.2), clamped to [Tmin, Tmax].
        [[nodiscard]] constexpr uint32_t threshold(uint32_t k, uint32_t bias) noexcept
        {
            if (k <= bias)
                return Tmin;
            return std::min(k - bias, Tmax);
        }

        /// Whether a bias adaptation follows the first delta, which is damped harder.
        enum class First_Delta : uint8_t
        {
            No,
            Yes,
        };

        /// The bias adaptation function (RFC 3492, section 6.1).
        [[nodiscard]] constexpr uint32_t adapt(uint32_t delta, uint32_t numPoints, First_Delta first) noexcept
        {
            delta = first == First_Delta::Yes ? delta / Damp : delta / 2;
            delta += delta / numPoints;
            auto k = uint32_t { 0 };
            while (delta > ((Base - Tmin) * Tmax) / 2)
            {
                delta /= Base - Tmin;
                k += Base;
            }
            return k + (((Base - Tmin + 1) * delta) / (delta + Skew));
        }

        [[nodiscard]] constexpr char encode_digit(uint32_t digit) noexcept
        {
            return digit < LetterDigits ? static_cast<char>('a' + digit) : static_cast<char>('0' + (digit - LetterDigits));
        }

        [[nodiscard]] constexpr std::optional<uint32_t> decode_digit(char c) noexcept
        {
            if (c >= 'a' && c <= 'z')
                return static_cast<uint32_t>(c - 'a');
            if (c >= 'A' && c <= 'Z')
                return static_cast<uint32_t>(c - 'A');
            if (c >= '0' && c <= '9')
                return static_cast<uint32_t>(c - '0') + LetterDigits;
            return std::nullopt;
        }

        [[nodiscard]] constexpr std::optional<uint32_t> checked_add(uint32_t a, uint32_t b) noexcept
        {
            if (b > MaxInt - a)
                return std::nullopt;
            return a + b;
        }

        [[nodiscard]] constexpr std::optional<uint32_t> checked_mul(uint32_t a, uint32_t b) noexcept
        {
            if (a != 0 && b > MaxInt / a)
                return std::nullopt;
            return a * b;
        }

        /// Appends the generalized variable-length integer q (RFC 3492, section 6.3).
        void append_delta(std::string& output, uint32_t q, uint32_t bias)
        {
            for (auto k = Base;; k += Base)
            {
                auto const t = threshold(k, bias);
                if (q < t)
                    break;
                output.push_back(encode_digit(t + ((q - t) % (Base - t))));
                q = (q - t) / (Base - t);
            }
            output.push_back(encode_digit(q));
        }
    } // namespace punycode
} // namespace

idna_result<std::string, Punycode_Error> punycode_encode(std::u32string_view input)
{
    using namespace punycode;

    if (!std::all_of(input.begin(), input.end(), is_scalar_value))
        return Punycode_Error::Invalid_Input;
    if (input.size() >= MaxInt)
        return Punycode_Error::Overflow;

    auto output = std::string {};
    output.reserve(input.size());
    for (auto const codepoint: input)
        if (codepoint < InitialN)
            output.push_back(static_cast<char>(codepoint));
    auto const basicCount = static_cast<uint32_t>(output.size());
    if (basicCount > 0)
        output.push_back(Delimiter);

    auto const total = static_cast<uint32_t>(input.size());
    auto n = InitialN;
    auto delta = uint32_t { 0 };
    auto bias = InitialBias;
    auto handled = basicCount;
    while (handled < total)
    {
        // The smallest code point not handled yet; one exists, since handled < total.
        auto m = MaxInt;
        for (auto const codepoint: input)
            if (codepoint >= n && codepoint < m)
                m = codepoint;

        auto const step = checked_mul(m - n, handled + 1);
        auto const advanced = step ? checked_add(delta, *step) : std::nullopt;
        if (!advanced)
            return Punycode_Error::Overflow;
        delta = *advanced;
        n = m;

        for (auto const codepoint: input)
        {
            if (codepoint < n)
            {
                if (delta == MaxInt)
                    return Punycode_Error::Overflow;
                ++delta;
            }
            if (codepoint != n)
                continue;
            append_delta(output, delta, bias);
            bias = adapt(delta, handled + 1, handled == basicCount ? First_Delta::Yes : First_Delta::No);
            delta = 0;
            ++handled;
        }
        if (delta == MaxInt)
            return Punycode_Error::Overflow;
        ++delta;
        ++n;
    }
    return output;
}

idna_result<std::u32string, Punycode_Error> punycode_decode(std::string_view input)
{
    using namespace punycode;

    if (input.size() >= MaxInt)
        return Punycode_Error::Overflow;

    // RFC 3492, section 6.2: "Let b = 0 if the input has no delimiter, otherwise the position of
    // the last one. Copy the first b code points, then begin consuming after the delimiter if
    // b > 0, otherwise at the start." A delimiter at position 0 therefore is consumed as a digit,
    // which it is not, and the input is refused.
    auto output = std::u32string {};
    output.reserve(input.size());
    auto extended = input;
    if (auto const b = input.rfind(Delimiter); b != std::string_view::npos && b > 0)
    {
        for (auto const c: input.substr(0, b))
        {
            if (static_cast<unsigned char>(c) >= InitialN)
                return Punycode_Error::Invalid_Input;
            output.push_back(static_cast<char32_t>(static_cast<unsigned char>(c)));
        }
        extended = input.substr(b + 1);
    }

    auto n = InitialN;
    auto i = uint32_t { 0 };
    auto bias = InitialBias;
    while (!extended.empty())
    {
        auto const oldI = i;
        auto w = uint32_t { 1 };
        for (auto k = Base;; k += Base)
        {
            if (extended.empty())
                return Punycode_Error::Invalid_Input;
            auto const digit = decode_digit(extended.front());
            extended.remove_prefix(1);
            if (!digit)
                return Punycode_Error::Invalid_Input;
            auto const weighted = checked_mul(*digit, w);
            auto const sum = weighted ? checked_add(i, *weighted) : std::nullopt;
            if (!sum)
                return Punycode_Error::Overflow;
            i = *sum;
            auto const t = threshold(k, bias);
            if (*digit < t)
                break;
            auto const nextW = checked_mul(w, Base - t);
            if (!nextW)
                return Punycode_Error::Overflow;
            w = *nextW;
        }
        auto const length = static_cast<uint32_t>(output.size()) + 1;
        bias = adapt(i - oldI, length, oldI == 0 ? First_Delta::Yes : First_Delta::No);
        auto const advanced = checked_add(n, i / length);
        if (!advanced)
            return Punycode_Error::Overflow;
        n = *advanced;
        i %= length;
        // n starts at InitialN and only grows, so it never falls below the basic code points.
        if (!is_scalar_value(static_cast<char32_t>(n)))
            return Punycode_Error::Invalid_Input;
        output.insert(output.begin() + static_cast<std::ptrdiff_t>(i), static_cast<char32_t>(n));
        ++i;
    }
    return output;
}

// ============================================================================
// UTS #46
// ============================================================================

namespace
{
    constexpr char32_t FullStop = U'.';
    constexpr char32_t HyphenMinus = U'-';
    constexpr char32_t ZeroWidthNonJoiner = 0x200C;
    constexpr char32_t ZeroWidthJoiner = 0x200D;
    constexpr uint8_t ViramaCombiningClass = 9;
    constexpr std::u32string_view AcePrefix = U"xn--";

    /// RFC 1035, section 2.3.4, as UTS #46 section 4.2 step 4 counts them.
    constexpr std::size_t MaxDomainNameLength = 253;
    constexpr std::size_t MaxLabelLength = 63;

    [[nodiscard]] bool is_ascii(std::u32string_view text) noexcept
    {
        return std::all_of(text.begin(), text.end(), [](char32_t c) { return c < 0x80; });
    }

    [[nodiscard]] bool is_on(Idna_Flag flag) noexcept
    {
        return flag == Idna_Flag::On;
    }

    [[nodiscard]] bool is_mark(char32_t codepoint) noexcept
    {
        auto const category = codepoint_properties::get(codepoint).general_category;
        return category == General_Category::Nonspacing_Mark || category == General_Category::Spacing_Mark
               || category == General_Category::Enclosing_Mark;
    }

    [[nodiscard]] Bidi_Class bidi_class_of(char32_t codepoint) noexcept
    {
        return codepoint_properties::get(codepoint).bidi_class;
    }

    [[nodiscard]] Joining_Type joining_type_of(char32_t codepoint) noexcept
    {
        return codepoint_properties::get(codepoint).joining_type;
    }

    /// Strict UTF-8 decoding: no overlong form, no surrogate, nothing past U+10FFFF, no truncation.
    [[nodiscard]] std::optional<std::u32string> decode_utf8(std::string_view text)
    {
        auto result = std::u32string {};
        result.reserve(text.size());
        while (!text.empty())
        {
            auto const lead = static_cast<unsigned char>(text.front());
            auto length = std::size_t { 0 };
            auto codepoint = char32_t { 0 };
            auto minimum = char32_t { 0 };
            if (lead < 0x80)
            {
                length = 1;
                codepoint = lead;
            }
            else if (lead >= 0xC2 && lead < 0xE0)
            {
                length = 2;
                codepoint = lead & 0x1Fu;
                minimum = 0x80;
            }
            else if (lead >= 0xE0 && lead < 0xF0)
            {
                length = 3;
                codepoint = lead & 0x0Fu;
                minimum = 0x800;
            }
            else if (lead >= 0xF0 && lead < 0xF5)
            {
                length = 4;
                codepoint = lead & 0x07u;
                minimum = 0x10000;
            }
            else
                return std::nullopt;
            if (text.size() < length)
                return std::nullopt;
            for (auto const byte: text.substr(1, length - 1))
            {
                auto const continuation = static_cast<unsigned char>(byte);
                if ((continuation & 0xC0u) != 0x80u)
                    return std::nullopt;
                codepoint = (codepoint << 6) | (continuation & 0x3Fu);
            }
            if (codepoint < minimum || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF))
                return std::nullopt;
            result.push_back(codepoint);
            text.remove_prefix(length);
        }
        return result;
    }

    /// UTS #46 section 4, step 1 (Nontransitional): each code point by its status.
    [[nodiscard]] std::u32string map_domain(std::u32string_view domain)
    {
        auto result = std::u32string {};
        result.reserve(domain.size());
        for (auto const codepoint: domain)
        {
            auto const [status, mapping] = idna_mapping_of(codepoint);
            switch (status)
            {
                case Idna_Status::Ignored: break;
                case Idna_Status::Mapped: result.append(mapping); break;
                case Idna_Status::Valid:
                case Idna_Status::Deviation:
                case Idna_Status::Disallowed: result.push_back(codepoint); break;
            }
        }
        return result;
    }

    /// RFC 5892, appendix A.1: a ZWNJ after a virama, or matching
    /// (Joining_Type:{L,D})(Joining_Type:T)*\u200C(Joining_Type:T)*(Joining_Type:{R,D}).
    [[nodiscard]] bool is_zwnj_in_context(std::u32string_view label, std::size_t index) noexcept
    {
        if (index > 0 && canonical_combining_class(label[index - 1]) == ViramaCombiningClass)
            return true;

        auto left = std::optional<Joining_Type> {};
        for (auto i = index; i > 0; --i)
        {
            auto const type = joining_type_of(label[i - 1]);
            if (type != Joining_Type::Transparent)
            {
                left = type;
                break;
            }
        }
        if (left != Joining_Type::Left_Joining && left != Joining_Type::Dual_Joining)
            return false;

        for (auto i = index + 1; i < label.size(); ++i)
        {
            auto const type = joining_type_of(label[i]);
            if (type != Joining_Type::Transparent)
                return type == Joining_Type::Right_Joining || type == Joining_Type::Dual_Joining;
        }
        return false;
    }

    /// RFC 5892, appendix A.1 and A.2, for every ZWNJ and ZWJ of the label.
    [[nodiscard]] bool has_joiners_in_context(std::u32string_view label) noexcept
    {
        for (std::size_t i = 0; i < label.size(); ++i)
        {
            if (label[i] == ZeroWidthNonJoiner && !is_zwnj_in_context(label, i))
                return false;
            if (label[i] == ZeroWidthJoiner && (i == 0 || canonical_combining_class(label[i - 1]) != ViramaCombiningClass))
                return false;
        }
        return true;
    }

    /// UTS #46 section 4.1, the validity criteria V1 to V7 and CheckJoiners. CheckBidi needs the
    /// whole domain name and is applied by the caller.
    [[nodiscard]] std::optional<Idna_Error> validate_label(std::u32string_view label, idna_options const& options)
    {
        // "Each of the following criteria must be satisfied for a non-empty label."
        if (label.empty())
            return std::nullopt;

        // V1 (NFC) is checked where an "xn--" label is decoded: any other label was normalized.
        if (is_on(options.check_hyphens))
        {
            if (label.size() >= 4 && label[2] == HyphenMinus && label[3] == HyphenMinus)
                return Idna_Error::Hyphen_At_Third_And_Fourth; // V2
            if (label.front() == HyphenMinus || label.back() == HyphenMinus)
                return Idna_Error::Hyphen_At_Start_Or_End; // V3
        }
        else if (label.substr(0, AcePrefix.size()) == AcePrefix)
            return Idna_Error::Ace_Prefix; // V4

        if (label.find(FullStop) != std::u32string_view::npos)
            return Idna_Error::Label_Separator; // V5

        if (is_mark(label.front()))
            return Idna_Error::Leading_Combining_Mark; // V6

        for (auto const codepoint: label) // V7, U1
        {
            auto const status = idna_mapping_of(codepoint).status;
            if (status != Idna_Status::Valid && status != Idna_Status::Deviation)
                return Idna_Error::Disallowed_Code_Point;
            if (is_on(options.use_std3_ascii_rules) && codepoint < 0x80
                && !((codepoint >= U'a' && codepoint <= U'z') || (codepoint >= U'0' && codepoint <= U'9')
                     || codepoint == HyphenMinus))
                return Idna_Error::Not_Std3_Ascii;
        }

        if (is_on(options.check_joiners) && !has_joiners_in_context(label))
            return Idna_Error::Context_J;

        return std::nullopt;
    }

    [[nodiscard]] bool is_rtl(Bidi_Class c) noexcept
    {
        return c == Bidi_Class::Right_To_Left || c == Bidi_Class::Arabic_Letter || c == Bidi_Class::Arabic_Number;
    }

    /// RFC 5893, section 2, conditions 1 to 6, for a non-empty label of a Bidi domain name.
    [[nodiscard]] bool satisfies_bidi_rule(std::u32string_view label) noexcept
    {
        using enum Bidi_Class;

        // 1. The first character must be L, R or AL.
        auto const first = bidi_class_of(label.front());
        auto const isRtlLabel = first == Right_To_Left || first == Arabic_Letter;
        if (!isRtlLabel && first != Left_To_Right)
            return false;

        // 3. and 6. look at the end of the label, past any trailing NSM.
        auto last = first;
        for (auto i = label.size(); i > 0; --i)
        {
            if (auto const c = bidi_class_of(label[i - 1]); c != Nonspacing_Mark)
            {
                last = c;
                break;
            }
        }

        auto hasEuropeanNumber = false;
        auto hasArabicNumber = false;
        for (auto const codepoint: label)
        {
            auto const c = bidi_class_of(codepoint);
            hasEuropeanNumber = hasEuropeanNumber || c == European_Number;
            hasArabicNumber = hasArabicNumber || c == Arabic_Number;
            auto const sharedAllowed = c == European_Number || c == European_Separator || c == Common_Separator
                                       || c == European_Terminator || c == Other_Neutral || c == Boundary_Neutral
                                       || c == Nonspacing_Mark;
            if (isRtlLabel && !(sharedAllowed || c == Right_To_Left || c == Arabic_Letter || c == Arabic_Number))
                return false; // 2.
            if (!isRtlLabel && !(sharedAllowed || c == Left_To_Right))
                return false; // 5.
        }

        if (isRtlLabel)
            return (last == Right_To_Left || last == Arabic_Letter || last == European_Number || last == Arabic_Number) // 3.
                   && !(hasEuropeanNumber && hasArabicNumber);                                                          // 4.
        return last == Left_To_Right || last == European_Number;                                                        // 6.
    }

    /// One label after Convert/Validate, and whether it was passed through undecoded under
    /// IgnoreInvalidPunycode (then it is ASCII and exempt from further checks).
    struct processed_label
    {
        std::u32string text;
        bool isUndecodedPunycode = false;
    };

    /// UTS #46 section 4, step 4, for one label.
    [[nodiscard]] idna_result<processed_label, Idna_Error> convert_label(std::u32string_view label, idna_options const& options)
    {
        if (label.size() > options.max_label_length)
            return Idna_Error::Input_Too_Long;

        if (label.substr(0, AcePrefix.size()) != AcePrefix)
        {
            if (auto const error = validate_label(label, options))
                return *error;
            return processed_label { std::u32string { label } };
        }

        if (!is_ascii(label))
            return Idna_Error::Invalid_Punycode;

        auto encoded = std::string {};
        encoded.reserve(label.size() - AcePrefix.size());
        for (auto const codepoint: label.substr(AcePrefix.size()))
            encoded.push_back(static_cast<char>(codepoint));

        auto decoded = punycode_decode(encoded);
        if (!decoded)
        {
            if (is_on(options.ignore_invalid_punycode))
                return processed_label { std::u32string { label }, true };
            return Idna_Error::Invalid_Punycode;
        }
        if (decoded->empty() || is_ascii(*decoded))
            return Idna_Error::Invalid_Punycode;
        if (!is_nfc(std::u32string_view { *decoded }))
            return Idna_Error::Not_Nfc; // V1
        if (auto const error = validate_label(*decoded, options))
            return *error;
        return processed_label { std::move(*decoded) };
    }

    [[nodiscard]] idna_result<std::vector<processed_label>, Idna_Error> process_labels(std::u32string_view domain,
                                                                                       idna_options const& options)
    {
        if (domain.size() > options.max_input_length)
            return Idna_Error::Input_Too_Long;

        auto const normalized = to_nfc(std::u32string_view { map_domain(domain) });

        auto labels = std::vector<processed_label> {};
        auto rest = std::u32string_view { normalized };
        while (true)
        {
            auto const end = rest.find(FullStop);
            auto label = convert_label(rest.substr(0, end), options);
            if (!label)
                return label.error();
            labels.push_back(std::move(*label));
            if (end == std::u32string_view::npos)
                break;
            rest.remove_prefix(end + 1);
        }

        // "A Bidi domain name is a domain name containing at least one character with Bidi_Class
        // R, AL, or AN." Every non-empty label of one must then satisfy the bidi rule.
        if (is_on(options.check_bidi))
        {
            auto const isBidiDomainName = std::any_of(labels.begin(), labels.end(), [](processed_label const& label) {
                return std::any_of(label.text.begin(), label.text.end(), [](char32_t c) { return is_rtl(bidi_class_of(c)); });
            });
            if (isBidiDomainName)
                for (auto const& label: labels)
                    if (!label.isUndecodedPunycode && !label.text.empty() && !satisfies_bidi_rule(label.text))
                        return Idna_Error::Bidi_Rule;
        }

        if (labels.size() == 1 && labels.front().text.empty())
            return Idna_Error::Empty_Domain_Name;

        return labels;
    }

    /// UTS #46 section 4.2, step 4.
    [[nodiscard]] std::optional<Idna_Error> verify_dns_length(std::string_view name)
    {
        // The root label (a trailing dot) is disallowed here, as it is an empty label.
        if (name.size() > MaxDomainNameLength)
            return Idna_Error::Domain_Name_Too_Long;
        while (true)
        {
            auto const end = name.find('.');
            auto const label = name.substr(0, end);
            if (label.empty())
                return Idna_Error::Empty_Label;
            if (label.size() > MaxLabelLength)
                return Idna_Error::Label_Too_Long;
            if (end == std::string_view::npos)
                return std::nullopt;
            name.remove_prefix(end + 1);
        }
    }

} // namespace

idna_result<std::u32string, Idna_Error> idna_process(std::u32string_view domain, idna_options const& options)
{
    auto labels = process_labels(domain, options);
    if (!labels)
        return labels.error();

    auto result = std::u32string {};
    for (auto const& label: *labels)
    {
        if (&label != &labels->front())
            result.push_back(FullStop);
        result += label.text;
    }
    return result;
}

idna_result<std::string, Idna_Error> idna_to_ascii(std::u32string_view domain, idna_options const& options)
{
    auto labels = process_labels(domain, options);
    if (!labels)
        return labels.error();

    auto result = std::string {};
    for (auto const& label: *labels)
    {
        if (&label != &labels->front())
            result.push_back('.');
        if (is_ascii(label.text))
        {
            std::transform(label.text.begin(), label.text.end(), std::back_inserter(result), [](char32_t c) {
                return static_cast<char>(c);
            });
            continue;
        }
        auto const encoded = punycode_encode(label.text);
        if (!encoded)
            return Idna_Error::Invalid_Punycode; // A3
        result += "xn--";
        result += *encoded;
    }

    if (is_on(options.verify_dns_length))
        if (auto const error = verify_dns_length(result))
            return *error;

    return result;
}

idna_result<std::string, Idna_Error> idna_to_ascii(std::string_view utf8Domain, idna_options const& options)
{
    if (utf8Domain.size() > options.max_input_length)
        return Idna_Error::Input_Too_Long;
    auto const decoded = decode_utf8(utf8Domain);
    if (!decoded)
        return Idna_Error::Invalid_Utf8;
    return idna_to_ascii(std::u32string_view { *decoded }, options);
}

} // namespace unicode
