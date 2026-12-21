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

#include <string>

namespace tablegen
{

/// Generates idna_mapping_data.{h,cpp}, the UTS #46 IDNA mapping table, from IdnaMappingTable.txt.
///
/// @param mappingTablePath Path to IdnaMappingTable.txt.
/// @param outputDir Directory the two files are written to.
/// @param namespaceName Namespace of the generated tables.
void generateIdnaFiles(std::string const& mappingTablePath, std::string const& outputDir, std::string const& namespaceName);

} // namespace tablegen
