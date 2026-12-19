/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 */

#ifndef _C_YAML_PARSER_H_
#define _C_YAML_PARSER_H_

#include "C_XmlData.hpp"
#include "string_t.hpp"

class C_YamlParser {
public:
  C_YamlParser();
  ~C_YamlParser();

  // Parse a single YAML file and append its top-level elements into P_root.
  // Returns 0 on success, -1 on error (diagnostics written via GEN_ERROR).
  int parse_file(const string_t &P_fileName, C_XmlData *P_root);

  // Convenience matching C_XmlParser::parse() for one or more YAML files.
  C_XmlData *parse(int P_nb, string_t *P_fileName, int *P_error);

  static bool is_yaml_filename(const string_t &P_fileName);
};

#endif // _C_YAML_PARSER_H_
