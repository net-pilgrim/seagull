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

#include "C_YamlParser.hpp"
#include "GeneratorError.h"
#include "GeneratorTrace.hpp"
#include "Utils.hpp"

#include <yaml.h>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace {

int parse_element_mapping(yaml_document_t *P_doc,
                          yaml_node_t *P_node,
                          const string_t &P_file,
                          C_XmlData **P_out);

int parse_children_sequence(yaml_document_t *P_doc,
                            yaml_node_t *P_seq,
                            const string_t &P_file,
                            C_XmlData *P_parent) {
  if (P_seq->type != YAML_SEQUENCE_NODE) {
    GEN_ERROR(E_GEN_FATAL_ERROR,
              "YAML error in [" << P_file << "] line ["
              << (P_seq->start_mark.line + 1)
              << "]: expected sequence of child elements");
    return -1;
  }

  for (yaml_node_item_t *L_it = P_seq->data.sequence.items.start;
       L_it < P_seq->data.sequence.items.top;
       ++L_it) {
    yaml_node_t *L_item = yaml_document_get_node(P_doc, *L_it);
    C_XmlData *L_child = NULL;
    if (L_item == NULL ||
        parse_element_mapping(P_doc, L_item, P_file, &L_child) != 0) {
      return -1;
    }
    P_parent->add_sub_data(L_child);
  }
  return 0;
}

int parse_element_mapping(yaml_document_t *P_doc,
                          yaml_node_t *P_node,
                          const string_t &P_file,
                          C_XmlData **P_out) {
  if (P_node->type != YAML_MAPPING_NODE) {
    GEN_ERROR(E_GEN_FATAL_ERROR,
              "YAML error in [" << P_file << "] line ["
              << (P_node->start_mark.line + 1)
              << "]: expected single-key mapping for element");
    return -1;
  }

  ptrdiff_t L_npairs = P_node->data.mapping.pairs.top -
                       P_node->data.mapping.pairs.start;
  if (L_npairs != 1) {
    GEN_ERROR(E_GEN_FATAL_ERROR,
              "YAML error in [" << P_file << "] line ["
              << (P_node->start_mark.line + 1)
              << "]: element mapping must have exactly 1 key (got "
              << L_npairs << "); wrap siblings in a sequence");
    return -1;
  }

  yaml_node_pair_t *L_pair = P_node->data.mapping.pairs.start;
  yaml_node_t *L_key = yaml_document_get_node(P_doc, L_pair->key);
  yaml_node_t *L_val = yaml_document_get_node(P_doc, L_pair->value);
  if (L_key == NULL || L_key->type != YAML_SCALAR_NODE || L_val == NULL) {
    GEN_ERROR(E_GEN_FATAL_ERROR,
              "YAML error in [" << P_file << "] line ["
              << (P_node->start_mark.line + 1)
              << "]: element tag must be a scalar");
    return -1;
  }

  const char *L_tag = reinterpret_cast<const char *>(L_key->data.scalar.value);
  C_XmlData *L_elem = NULL;
  NEW_VAR(L_elem, C_XmlData(const_cast<char *>(L_tag)));

  if (L_val->type == YAML_SCALAR_NODE) {
    const char *L_sval = reinterpret_cast<const char *>(L_val->data.scalar.value);
    size_t L_slen = L_val->data.scalar.length;
    if (strcmp(L_tag, "CDATA") == 0) {
      if (L_slen > 0 || L_val->data.scalar.style != YAML_PLAIN_SCALAR_STYLE) {
        C_XmlData::C_XmlField *L_field = NULL;
        NEW_VAR(L_field,
                C_XmlData::C_XmlField(const_cast<char *>("value"),
                                      const_cast<char *>(L_sval)));
        L_elem->add_field(L_field);
      }
    } else if (L_slen > 0 || L_val->data.scalar.style != YAML_PLAIN_SCALAR_STYLE) {
      GEN_ERROR(E_GEN_FATAL_ERROR,
                "YAML error in [" << P_file << "] line ["
                << (L_val->start_mark.line + 1)
                << "]: element [" << L_tag
                << "] expects a mapping, sequence, or empty value");
      DELETE_VAR(L_elem);
      return -1;
    }
  } else if (L_val->type == YAML_SEQUENCE_NODE) {
    if (parse_children_sequence(P_doc, L_val, P_file, L_elem) != 0) {
      DELETE_VAR(L_elem);
      return -1;
    }
  } else if (L_val->type == YAML_MAPPING_NODE) {
    for (yaml_node_pair_t *L_ap = L_val->data.mapping.pairs.start;
         L_ap < L_val->data.mapping.pairs.top;
         ++L_ap) {
      yaml_node_t *L_ak = yaml_document_get_node(P_doc, L_ap->key);
      yaml_node_t *L_av = yaml_document_get_node(P_doc, L_ap->value);
      if (L_ak == NULL || L_ak->type != YAML_SCALAR_NODE || L_av == NULL) {
        GEN_ERROR(E_GEN_FATAL_ERROR,
                  "YAML error in [" << P_file << "] line ["
                  << (L_val->start_mark.line + 1)
                  << "]: attribute name on [" << L_tag << "] must be a scalar");
        DELETE_VAR(L_elem);
        return -1;
      }

      const char *L_aname = reinterpret_cast<const char *>(L_ak->data.scalar.value);
      if (strcmp(L_aname, "body") == 0) {
        if (L_av->type == YAML_SCALAR_NODE &&
            L_av->data.scalar.length == 0 &&
            L_av->data.scalar.style == YAML_PLAIN_SCALAR_STYLE) {
          continue;
        }
        if (parse_children_sequence(P_doc, L_av, P_file, L_elem) != 0) {
          DELETE_VAR(L_elem);
          return -1;
        }
      } else {
        if (L_av->type != YAML_SCALAR_NODE) {
          GEN_ERROR(E_GEN_FATAL_ERROR,
                    "YAML error in [" << P_file << "] line ["
                    << (L_av->start_mark.line + 1)
                    << "]: attribute [" << L_aname << "] on [" << L_tag
                    << "] must be a scalar (put child elements under 'body:')");
          DELETE_VAR(L_elem);
          return -1;
        }
        const char *L_aval = reinterpret_cast<const char *>(L_av->data.scalar.value);
        C_XmlData::C_XmlField *L_field = NULL;
        NEW_VAR(L_field,
                C_XmlData::C_XmlField(const_cast<char *>(L_aname),
                                      const_cast<char *>(L_aval)));
        L_elem->add_field(L_field);
      }
    }
  }

  *P_out = L_elem;
  return 0;
}

} // namespace

C_YamlParser::C_YamlParser() {}
C_YamlParser::~C_YamlParser() {}

bool C_YamlParser::is_yaml_filename(const string_t &P_fileName) {
  size_t L_dot = P_fileName.rfind('.');
  if (L_dot == string_t::npos) {
    return false;
  }
  string_t L_ext = P_fileName.substr(L_dot + 1);
  for (size_t L_i = 0; L_i < L_ext.size(); ++L_i) {
    L_ext[L_i] = static_cast<char>(
        std::tolower(static_cast<unsigned char>(L_ext[L_i])));
  }
  return (L_ext == "yaml" || L_ext == "yml");
}

int C_YamlParser::parse_file(const string_t &P_fileName, C_XmlData *P_root) {
  FILE *L_fd = fopen(P_fileName.c_str(), "r");
  if (L_fd == NULL) {
    GEN_FATAL(E_GEN_FATAL_ERROR,
              "Unable to open file [" << P_fileName << "]");
    return -1;
  }

  yaml_parser_t L_parser;
  if (!yaml_parser_initialize(&L_parser)) {
    fclose(L_fd);
    GEN_ERROR(E_GEN_FATAL_ERROR, "Unable to initialize YAML parser");
    return -1;
  }
  yaml_parser_set_input_file(&L_parser, L_fd);

  int L_ret = 0;
  for (;;) {
    yaml_document_t L_doc;
    if (!yaml_parser_load(&L_parser, &L_doc)) {
      GEN_ERROR(E_GEN_FATAL_ERROR,
                "YAML syntax error on file [" << P_fileName
                << "] near line [" << (L_parser.problem_mark.line + 1)
                << "] col [" << (L_parser.problem_mark.column + 1)
                << "]: " << (L_parser.problem ? L_parser.problem : "unknown"));
      L_ret = -1;
      break;
    }

    yaml_node_t *L_docRoot = yaml_document_get_root_node(&L_doc);
    if (L_docRoot == NULL) {
      yaml_document_delete(&L_doc);
      break;
    }

    if (L_docRoot->type == YAML_SEQUENCE_NODE) {
      L_ret = parse_children_sequence(&L_doc, L_docRoot, P_fileName, P_root);
    } else if (L_docRoot->type == YAML_MAPPING_NODE) {
      C_XmlData *L_elem = NULL;
      L_ret = parse_element_mapping(&L_doc, L_docRoot, P_fileName, &L_elem);
      if (L_ret == 0) {
        P_root->add_sub_data(L_elem);
      }
    } else {
      GEN_ERROR(E_GEN_FATAL_ERROR,
                "YAML error in [" << P_fileName << "] line ["
                << (L_docRoot->start_mark.line + 1)
                << "]: document root must be a mapping or sequence");
      L_ret = -1;
    }

    yaml_document_delete(&L_doc);
    if (L_ret != 0) {
      break;
    }
  }

  yaml_parser_delete(&L_parser);
  fclose(L_fd);
  return L_ret;
}

C_XmlData *C_YamlParser::parse(int P_nb, string_t *P_fileName, int *P_error) {
  C_XmlData *L_root = NULL;
  NEW_VAR(L_root, C_XmlData(const_cast<char *>("")));
  *P_error = 0;

  for (int L_i = 0; L_i < P_nb; ++L_i) {
    if (parse_file(P_fileName[L_i], L_root) != 0) {
      *P_error = -1;
      DELETE_VAR(L_root);
      return NULL;
    }
  }
  return L_root;
}
