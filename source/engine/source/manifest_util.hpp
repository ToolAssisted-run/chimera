/* manifest_util.hpp - the rules of the project's file list, which names
 * files by hash: bare names, slot ids, well-formed SHA1s, cue references.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace chimera {
namespace manifest {

/* bare means bare: no separators, no traversal, nothing empty */
bool bareName(const std::string &n);

/* a slot id: lowercase letters, digits, '_' or '-', nonempty */
bool validSlot(const std::string &s);

std::string upperHex(std::string s);

/* 40 uppercase hex characters */
bool validSha1(const std::string &s);

/* everything up to and including the last separator; "" for a bare path */
std::string folderOf(const std::string &path);

/* The file names a cue sheet references: FILE "name" TYPE lines (quotes
 * optional). The cue decides - a listed cue whose references are not listed
 * would let unhashed bytes reach the machine. */
std::vector<std::string> cueReferences(const std::vector<uint8_t> &bytes);

bool hasCueSuffix(const std::string &name);

} // namespace manifest
} // namespace chimera
