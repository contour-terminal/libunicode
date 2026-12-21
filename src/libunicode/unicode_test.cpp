/**
 * This file is part of the "libunicode" project
 *   Copyright (c) 2020 Christian Parpart <christian@parpart.family>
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
#include <libunicode/ucd.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace unicode;

TEST_CASE("script_extensions.has_extensions", "[script_extensions]")
{
    // U+3001 IDEOGRAPHIC COMMA has script extensions (Bopo, Hang, Hani, Hira, Kana, Yiii)
    auto const exts = script_extensions(U'\u3001');
    REQUIRE(exts.has_value());
    CHECK(exts->size() > 1);
    CHECK(std::ranges::find(*exts, Script::Han) != exts->end());
}

TEST_CASE("script_extensions.no_extensions", "[script_extensions]")
{
    // U+0041 LATIN CAPITAL LETTER A has no script extensions
    auto const exts = script_extensions(U'A');
    CHECK_FALSE(exts.has_value());
}

TEST_CASE("script_extensions.stable_pointer", "[script_extensions]")
{
    // Returned spans should point to the same static data on repeated calls.
    auto const a = script_extensions(U'\u3001');
    auto const b = script_extensions(U'\u3001');
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->data() == b->data());
}

TEST_CASE("codepoint_properties.bidi_class_and_joining_type", "[codepoint_properties]")
{
    CHECK(codepoint_properties::get(U'a').bidi_class == Bidi_Class::Left_To_Right);
    CHECK(codepoint_properties::get(U'1').bidi_class == Bidi_Class::European_Number);
    CHECK(codepoint_properties::get(0x05D0).bidi_class == Bidi_Class::Right_To_Left);   // HEBREW LETTER ALEF
    CHECK(codepoint_properties::get(0x0627).bidi_class == Bidi_Class::Arabic_Letter);   // ARABIC LETTER ALEF
    CHECK(codepoint_properties::get(0x0661).bidi_class == Bidi_Class::Arabic_Number);   // ARABIC-INDIC DIGIT ONE
    CHECK(codepoint_properties::get(0x0301).bidi_class == Bidi_Class::Nonspacing_Mark); // COMBINING ACUTE ACCENT
    CHECK(codepoint_properties::get(0x05FF).bidi_class == Bidi_Class::Right_To_Left);   // unassigned, @missing default

    CHECK(codepoint_properties::get(U'a').joining_type == Joining_Type::Non_Joining);
    CHECK(codepoint_properties::get(0x0628).joining_type == Joining_Type::Dual_Joining);  // ARABIC LETTER BEH
    CHECK(codepoint_properties::get(0x0627).joining_type == Joining_Type::Right_Joining); // ARABIC LETTER ALEF
    CHECK(codepoint_properties::get(0x200D).joining_type == Joining_Type::Join_Causing);  // ZWJ
    CHECK(codepoint_properties::get(0x0301).joining_type == Joining_Type::Transparent);
}
