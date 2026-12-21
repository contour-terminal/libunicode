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
#pragma once

/// @file
/// Unicode IDNA Compatibility Processing (UTS #46) and Punycode (RFC 3492).
///
/// Only Nontransitional Processing is provided: Transitional Processing is deprecated by UTS #46.
/// All of it is iterative, and every input is bounded before anything proportional to it is
/// allocated: see idna_options::max_input_length and idna_options::max_label_length.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace unicode
{

// ============================================================================
// Mapping table
// ============================================================================

/// The status of a code point in the IDNA Mapping Table (UTS #46, section 5).
///
/// Since Unicode 16.0 the table has no disallowed_STD3_valid or disallowed_STD3_mapped status:
/// UseSTD3ASCIIRules is a validity criterion instead (UTS #46, section 4.1.1).
enum class Idna_Status : uint8_t
{
    Valid,      ///< The code point is kept.
    Ignored,    ///< The code point is removed.
    Mapped,     ///< The code point is replaced by its mapping.
    Deviation,  ///< Kept by Nontransitional Processing; Transitional Processing would map it.
    Disallowed, ///< The code point is kept, and fails validity criterion V7.
};

/// A code point's entry of the IDNA Mapping Table.
struct idna_mapping
{
    Idna_Status status = Idna_Status::Disallowed;

    /// The replacement for status Mapped, and the (unused) transitional one for Deviation.
    /// Points into static storage; empty for every other status.
    std::u32string_view mapping;
};

/// Looks up a code point in the IDNA Mapping Table of the Unicode version libunicode was built with.
/// @param codepoint The code point. Anything past U+10FFFF is Disallowed.
/// @return Its status and mapping.
[[nodiscard]] idna_mapping idna_mapping_of(char32_t codepoint) noexcept;

// ============================================================================
// Results
// ============================================================================

/// Either a value or the reason there is none: a minimal std::expected for C++20.
template <typename T, typename E>
class idna_result
{
  public:
    idna_result(T value): _state { std::in_place_index<0>, std::move(value) } {}
    idna_result(E error): _state { std::in_place_index<1>, error } {}

    [[nodiscard]] bool has_value() const noexcept { return _state.index() == 0; }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }

    /// The value. Precondition: has_value().
    [[nodiscard]] T const& value() const& { return std::get<0>(_state); }
    [[nodiscard]] T& value() & { return std::get<0>(_state); }
    [[nodiscard]] T&& value() && { return std::get<0>(std::move(_state)); }
    [[nodiscard]] T const& operator*() const& { return value(); }
    [[nodiscard]] T& operator*() & { return value(); }
    [[nodiscard]] T&& operator*() && { return std::move(*this).value(); }
    [[nodiscard]] T const* operator->() const { return &value(); }

    /// The reason. Precondition: !has_value().
    [[nodiscard]] E error() const { return std::get<1>(_state); }

  private:
    std::variant<T, E> _state;
};

// ============================================================================
// Punycode (RFC 3492)
// ============================================================================

/// Why Punycode refused its input.
enum class Punycode_Error : uint8_t
{
    Invalid_Input, ///< Not a Punycode string, or a code point that is not a Unicode scalar value.
    Overflow,      ///< A value outgrew the 32-bit integers of RFC 3492, section 6.4.
};

/// Encodes code points as Punycode (RFC 3492, section 6.3), without the "xn--" prefix.
///
/// The cost is quadratic in the input's length; bound it before calling (idna_to_ascii() does).
/// @param input Unicode scalar values.
/// @return The basic code points, a delimiter if there were any, then the encoded deltas, with
///         digits in lower case.
[[nodiscard]] idna_result<std::string, Punycode_Error> punycode_encode(std::u32string_view input);

/// Decodes Punycode (RFC 3492, section 6.2), without the "xn--" prefix.
///
/// As RFC 3492 specifies, a delimiter at position 0 is not a delimiter but a (non-digit) first
/// character, so "-ls8h" is refused. The cost is quadratic in the input's length.
/// @param input The basic code points of a Punycode string.
/// @return The decoded code points.
[[nodiscard]] idna_result<std::u32string, Punycode_Error> punycode_decode(std::string_view input);

// ============================================================================
// UTS #46 processing and ToASCII
// ============================================================================

/// Whether one of UTS #46's boolean flags is set.
enum class Idna_Flag : uint8_t
{
    Off,
    On,
};

/// The input flags of UTS #46 ToASCII and Processing (Nontransitional only), and the input bounds.
///
/// The defaults are those of the URL Standard's "domain to ASCII" with beStrict false.
///
/// The URL Standard's check for forbidden domain code points (such as U+0025 PERCENT SIGN or
/// U+002F SOLIDUS), which it applies to ToASCII's result when UseSTD3ASCIIRules is off, is not part
/// of UTS #46 and is not done here: a URL parser must apply it itself.
struct idna_options
{
    Idna_Flag check_hyphens = Idna_Flag::Off;           ///< CheckHyphens (V2, V3; V4 when off).
    Idna_Flag check_bidi = Idna_Flag::On;               ///< CheckBidi (RFC 5893, section 2).
    Idna_Flag check_joiners = Idna_Flag::On;            ///< CheckJoiners (RFC 5892, appendix A).
    Idna_Flag use_std3_ascii_rules = Idna_Flag::Off;    ///< UseSTD3ASCIIRules (section 4.1.1).
    Idna_Flag verify_dns_length = Idna_Flag::Off;       ///< VerifyDnsLength (ToASCII only).
    Idna_Flag ignore_invalid_punycode = Idna_Flag::Off; ///< IgnoreInvalidPunycode.

    /// The longest input accepted, in code units (bytes of UTF-8, code points of UTF-32). A longer
    /// one is refused before anything is allocated.
    ///
    /// It is also the only bound on NFC normalization: its canonical ordering is an insertion sort,
    /// quadratic in the length of a run of combining marks, and a run may be as long as the input.
    std::size_t max_input_length = 4096;

    /// The longest label accepted after mapping and normalization, in code points, and the longest
    /// "xn--" label decoded. Punycode is quadratic in a label's length; this bounds its cost.
    std::size_t max_label_length = 1024;
};

/// Why a domain name was refused: the first failure found. The UTS #46 / IdnaTestV2.txt status
/// code each one corresponds to is given in brackets.
enum class Idna_Error : uint8_t
{
    Invalid_Utf8,               ///< The UTF-8 input is ill-formed (overlong, surrogate, truncated).
    Input_Too_Long,             ///< Longer than max_input_length, or a label longer than max_label_length.
    Empty_Domain_Name,          ///< Nothing is left: the input is empty, or every code point was ignored.
    Disallowed_Code_Point,      ///< A code point is neither valid nor a deviation [V7].
    Not_Std3_Ascii,             ///< An ASCII code point other than a-z, 0-9 and '-' under UseSTD3ASCIIRules [U1].
    Invalid_Punycode,           ///< An "xn--" label is non-ASCII, not Punycode, or decodes to nothing or ASCII [P4, A3].
    Not_Nfc,                    ///< A decoded "xn--" label is not in NFC [V1].
    Hyphen_At_Third_And_Fourth, ///< "--" in the third and fourth position under CheckHyphens [V2].
    Hyphen_At_Start_Or_End,     ///< A label begins or ends with '-' under CheckHyphens [V3].
    Ace_Prefix,                 ///< A decoded label begins with "xn--" while CheckHyphens is off [V4].
    Label_Separator,            ///< A label holds a U+002E FULL STOP [V5]; unreachable, see idna_process().
    Leading_Combining_Mark,     ///< A label begins with General_Category=Mark [V6].
    Context_J,                  ///< A ZWNJ or ZWJ outside the context RFC 5892, appendix A allows [C1, C2].
    Bidi_Rule,                  ///< A label of a Bidi domain name breaks RFC 5893, section 2 [B1-B6].
    Empty_Label,                ///< An empty label, the root label included, under VerifyDnsLength [A4_2].
    Label_Too_Long,             ///< A label longer than 63 bytes under VerifyDnsLength [A4_2].
    Domain_Name_Too_Long,       ///< More than 253 bytes under VerifyDnsLength [A4_1].
};

/// UTS #46 section 4, Processing (Nontransitional): map, normalize to NFC, break into labels, and
/// convert and validate each label, then apply CheckBidi to a Bidi domain name.
///
/// The result is the domain name with every "xn--" label decoded: ToUnicode's output, where
/// ToUnicode would record no error.
///
/// About V5 (no U+002E FULL STOP in a label): it cannot fail here. The labels are split at every
/// U+002E after mapping and normalization, so a label taken from the input holds none; and Punycode
/// copies ASCII code points literally (only code points from U+0080 up are delta-encoded), so a
/// U+002E in a decoded "xn--" label would have been in the encoded label too, and split it. The
/// check is kept, as Label_Separator, so that the criteria stay complete should either change.
///
/// A name that is empty after processing, such as one of ignored code points only (U+00AD,
/// U+FE0F), is refused as Empty_Domain_Name, never returned as an empty success.
/// @param domain The domain name, as code points.
/// @param options The flags and bounds.
/// @return The processed domain name, or the first error found.
[[nodiscard]] idna_result<std::u32string, Idna_Error> idna_process(std::u32string_view domain, idna_options const& options = {});

/// UTS #46 section 4.2, ToASCII (Nontransitional).
///
/// Refuses an empty result (Empty_Domain_Name) whatever VerifyDnsLength says.
/// With IgnoreInvalidPunycode, an "xn--" label that does not decode is passed through unchanged and
/// is not validated further. This is a deliberate deviation from UTS #46: it leaves the label in
/// place too, but then records an error for it, because the label holds only ASCII code points
/// (section 4, step 4), and following the letter would make the flag meaningless.
/// @param domain The domain name, as code points.
/// @param options The flags and bounds.
/// @return The ASCII domain name, or the first error found.
[[nodiscard]] idna_result<std::string, Idna_Error> idna_to_ascii(std::u32string_view domain, idna_options const& options = {});

/// UTS #46 ToASCII of a UTF-8 domain name. Ill-formed UTF-8 is refused as Invalid_Utf8.
/// @param utf8Domain The domain name, in UTF-8.
/// @param options The flags and bounds; max_input_length counts bytes.
/// @return The ASCII domain name, or the first error found.
[[nodiscard]] idna_result<std::string, Idna_Error> idna_to_ascii(std::string_view utf8Domain, idna_options const& options = {});

} // namespace unicode
