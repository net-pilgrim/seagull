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

#include "C_XmlData.hpp"
#include "C_XmlParser.hpp"
#include "C_YamlParser.hpp"
#include "GeneratorTrace.hpp"
#include "Utils.hpp"

#include <yaml.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

const char *canonical_tag(const char *P_name) {
  if (P_name == NULL) {
    return "";
  }
  // Seagull's XML grammar sets yytext="[" for <![CDATA[...]]> nodes.
  return (strcmp(P_name, "[") == 0) ? "CDATA" : P_name;
}

bool has_ctrl_or_cr(const char *P_s) {
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(P_s);
       *p != '\0'; ++p) {
    if (*p == '\r' || (*p < 0x20 && *p != '\n' && *p != '\t') || *p == 0x7f) {
      return true;
    }
  }
  return false;
}

bool emit_scalar(yaml_emitter_t *P_emitter,
                 const char *P_val,
                 bool P_prefer_block,
                 bool P_allow_empty_plain = false) {
  if (P_val == NULL) {
    P_val = "";
  }
  size_t L_len = strlen(P_val);
  yaml_scalar_style_t L_style = YAML_ANY_SCALAR_STYLE;

  if (L_len == 0) {
    L_style = P_allow_empty_plain ? YAML_PLAIN_SCALAR_STYLE
                                  : YAML_DOUBLE_QUOTED_SCALAR_STYLE;
  } else if (has_ctrl_or_cr(P_val)) {
    L_style = YAML_DOUBLE_QUOTED_SCALAR_STYLE;
  } else if (P_prefer_block && strchr(P_val, '\n') != NULL) {
    L_style = YAML_LITERAL_SCALAR_STYLE;
  }

  yaml_event_t L_ev;
  if (!yaml_scalar_event_initialize(
          &L_ev, NULL, NULL,
          reinterpret_cast<yaml_char_t *>(const_cast<char *>(P_val)),
          static_cast<int>(L_len), 1, 1, L_style)) {
    return false;
  }
  return yaml_emitter_emit(P_emitter, &L_ev) != 0;
}

bool emit_element(yaml_emitter_t *P_emitter, C_XmlData *P_node);

bool emit_sequence(yaml_emitter_t *P_emitter,
                   const std::vector<C_XmlData *> &P_items) {
  yaml_event_t L_ev;
  if (!yaml_sequence_start_event_initialize(
          &L_ev, NULL, NULL, 1, YAML_BLOCK_SEQUENCE_STYLE) ||
      !yaml_emitter_emit(P_emitter, &L_ev)) {
    return false;
  }
  for (size_t i = 0; i < P_items.size(); ++i) {
    if (!emit_element(P_emitter, P_items[i])) {
      return false;
    }
  }
  if (!yaml_sequence_end_event_initialize(&L_ev) ||
      !yaml_emitter_emit(P_emitter, &L_ev)) {
    return false;
  }
  return true;
}

bool emit_element(yaml_emitter_t *P_emitter, C_XmlData *P_node) {
  const char *L_tag = canonical_tag(P_node->get_name());
  C_XmlData::T_pXmlField_List L_fields = P_node->get_fields();
  T_pXmlData_List L_subs = P_node->get_sub_data();

  std::vector<C_XmlData *> L_children;
  for (T_XmlData_List::iterator it = L_subs->begin(); it != L_subs->end(); ++it) {
    if (*it != NULL && strcmp((*it)->get_name(), "xml") != 0) {
      L_children.push_back(*it);
    }
  }

  yaml_event_t L_ev;
  if (!yaml_mapping_start_event_initialize(
          &L_ev, NULL, NULL, 1, YAML_BLOCK_MAPPING_STYLE) ||
      !yaml_emitter_emit(P_emitter, &L_ev)) {
    return false;
  }
  if (!emit_scalar(P_emitter, L_tag, false)) {
    return false;
  }

  if (strcmp(L_tag, "CDATA") == 0 && L_fields->size() == 1 && L_children.empty()) {
    C_XmlData::C_XmlField *L_f = *L_fields->begin();
    if (strcmp(L_f->get_name(), "value") == 0) {
      if (!emit_scalar(P_emitter, L_f->get_value(), true)) {
        return false;
      }
      if (!yaml_mapping_end_event_initialize(&L_ev) ||
          !yaml_emitter_emit(P_emitter, &L_ev)) {
        return false;
      }
      return true;
    }
  }

  if (L_fields->empty() && L_children.empty()) {
    if (!emit_scalar(P_emitter, "", false, true)) {
      return false;
    }
  } else if (L_fields->empty()) {
    if (!emit_sequence(P_emitter, L_children)) {
      return false;
    }
  } else {
    if (!yaml_mapping_start_event_initialize(
            &L_ev, NULL, NULL, 1, YAML_BLOCK_MAPPING_STYLE) ||
        !yaml_emitter_emit(P_emitter, &L_ev)) {
      return false;
    }
    for (C_XmlData::T_XmlField_List::iterator fit = L_fields->begin();
         fit != L_fields->end(); ++fit) {
      if (!emit_scalar(P_emitter, (*fit)->get_name(), false) ||
          !emit_scalar(P_emitter, (*fit)->get_value(), false)) {
        return false;
      }
    }
    if (!L_children.empty()) {
      if (!emit_scalar(P_emitter, "body", false) ||
          !emit_sequence(P_emitter, L_children)) {
        return false;
      }
    }
    if (!yaml_mapping_end_event_initialize(&L_ev) ||
        !yaml_emitter_emit(P_emitter, &L_ev)) {
      return false;
    }
  }

  if (!yaml_mapping_end_event_initialize(&L_ev) ||
      !yaml_emitter_emit(P_emitter, &L_ev)) {
    return false;
  }
  return true;
}

int emit_yaml_file(C_XmlData *P_root, FILE *P_out) {
  std::vector<C_XmlData *> L_top;
  T_pXmlData_List L_subs = P_root->get_sub_data();
  for (T_XmlData_List::iterator it = L_subs->begin(); it != L_subs->end(); ++it) {
    if (*it != NULL && strcmp((*it)->get_name(), "xml") != 0) {
      L_top.push_back(*it);
    }
  }

  yaml_emitter_t L_emitter;
  if (!yaml_emitter_initialize(&L_emitter)) {
    fprintf(stderr, "xml2yaml: failed to initialize YAML emitter\n");
    return -1;
  }
  yaml_emitter_set_output_file(&L_emitter, P_out);
  yaml_emitter_set_unicode(&L_emitter, 1);
  yaml_emitter_set_width(&L_emitter, -1);

  yaml_event_t L_ev;
  bool L_ok =
      yaml_stream_start_event_initialize(&L_ev, YAML_UTF8_ENCODING) &&
      yaml_emitter_emit(&L_emitter, &L_ev) &&
      yaml_document_start_event_initialize(&L_ev, NULL, NULL, NULL, 1) &&
      yaml_emitter_emit(&L_emitter, &L_ev);

  if (L_ok) {
    if (L_top.size() == 1) {
      L_ok = emit_element(&L_emitter, L_top[0]);
    } else if (!L_top.empty()) {
      L_ok = emit_sequence(&L_emitter, L_top);
    }
  }

  if (L_ok) {
    L_ok = yaml_document_end_event_initialize(&L_ev, 1) &&
           yaml_emitter_emit(&L_emitter, &L_ev) &&
           yaml_stream_end_event_initialize(&L_ev) &&
           yaml_emitter_emit(&L_emitter, &L_ev);
  }

  if (!L_ok) {
    fprintf(stderr, "xml2yaml: emitter error: %s\n",
            L_emitter.problem ? L_emitter.problem : "unknown");
  }
  yaml_emitter_delete(&L_emitter);
  return L_ok ? 0 : -1;
}

bool trees_equal(C_XmlData *P_xml, C_XmlData *P_yaml, const std::string &P_path) {
  const char *L_xn = canonical_tag(P_xml->get_name());
  const char *L_yn = canonical_tag(P_yaml->get_name());
  if (strcmp(L_xn, L_yn) != 0) {
    fprintf(stderr, "xml2yaml verify mismatch at %s: tag '%s' vs '%s'\n",
            P_path.c_str(), L_xn, L_yn);
    return false;
  }

  std::string L_here = P_path + "/" + L_xn;
  C_XmlData::T_pXmlField_List L_xf = P_xml->get_fields();
  C_XmlData::T_pXmlField_List L_yf = P_yaml->get_fields();
  if (L_xf->size() != L_yf->size()) {
    fprintf(stderr, "xml2yaml verify mismatch at %s: field count %zu vs %zu\n",
            L_here.c_str(), L_xf->size(), L_yf->size());
    return false;
  }

  C_XmlData::T_XmlField_List::iterator xfi = L_xf->begin();
  C_XmlData::T_XmlField_List::iterator yfi = L_yf->begin();
  for (; xfi != L_xf->end(); ++xfi, ++yfi) {
    const char *xk = (*xfi)->get_name() ? (*xfi)->get_name() : "";
    const char *yk = (*yfi)->get_name() ? (*yfi)->get_name() : "";
    const char *xv = (*xfi)->get_value() ? (*xfi)->get_value() : "";
    const char *yv = (*yfi)->get_value() ? (*yfi)->get_value() : "";
    if (strcmp(xk, yk) != 0 || strcmp(xv, yv) != 0) {
      fprintf(stderr,
              "xml2yaml verify mismatch at %s: field (%s='%s') vs (%s='%s')\n",
              L_here.c_str(), xk, xv, yk, yv);
      return false;
    }
  }

  std::vector<C_XmlData *> L_xc, L_yc;
  for (T_XmlData_List::iterator it = P_xml->get_sub_data()->begin();
       it != P_xml->get_sub_data()->end(); ++it) {
    if (*it != NULL && strcmp((*it)->get_name(), "xml") != 0) {
      L_xc.push_back(*it);
    }
  }
  for (T_XmlData_List::iterator it = P_yaml->get_sub_data()->begin();
       it != P_yaml->get_sub_data()->end(); ++it) {
    if (*it != NULL) {
      L_yc.push_back(*it);
    }
  }

  if (L_xc.size() != L_yc.size()) {
    fprintf(stderr, "xml2yaml verify mismatch at %s: child count %zu vs %zu\n",
            L_here.c_str(), L_xc.size(), L_yc.size());
    return false;
  }
  for (size_t i = 0; i < L_xc.size(); ++i) {
    if (!trees_equal(L_xc[i], L_yc[i], L_here)) {
      return false;
    }
  }
  return true;
}

void usage(const char *P_argv0) {
  fprintf(stderr,
          "Usage: %s [--verify] <input.xml> [output.yaml]\n"
          "  Converts a Seagull XML config/dictionary/scenario to YAML.\n"
          "  --verify: re-parse emitted YAML and assert identical C_XmlData tree.\n",
          P_argv0);
}

} // namespace

int main(int argc, char **argv) {
  bool L_verify = false;
  int L_arg = 1;
  if (argc > 1 && strcmp(argv[1], "--verify") == 0) {
    L_verify = true;
    L_arg = 2;
  }
  if (argc - L_arg < 1 || argc - L_arg > 2) {
    usage(argv[0]);
    return 1;
  }

  string_t L_inPath(argv[L_arg]);
  const char *L_outPath = (argc - L_arg == 2) ? argv[L_arg + 1] : NULL;

  C_XmlParser L_xmlParser;
  int L_err = 0;
  C_XmlData *L_xmlTree = L_xmlParser.parse(1, &L_inPath, &L_err);
  if (L_err != 0 || L_xmlTree == NULL) {
    fprintf(stderr, "xml2yaml: failed to parse XML '%s'\n", L_inPath.c_str());
    DELETE_VAR(L_xmlTree);
    return 1;
  }

  char L_tmpPath[] = "/tmp/xml2yaml-XXXXXX";
  const char *L_writePath = L_outPath;
  FILE *L_out = stdout;
  bool L_usedTmp = false;

  if (L_writePath != NULL) {
    L_out = fopen(L_writePath, "w");
    if (L_out == NULL) {
      perror(L_writePath);
      DELETE_VAR(L_xmlTree);
      return 1;
    }
  } else if (L_verify) {
    int L_fd = mkstemp(L_tmpPath);
    if (L_fd < 0) {
      perror("mkstemp");
      DELETE_VAR(L_xmlTree);
      return 1;
    }
    L_out = fdopen(L_fd, "w");
    if (L_out == NULL) {
      close(L_fd);
      unlink(L_tmpPath);
      DELETE_VAR(L_xmlTree);
      return 1;
    }
    L_writePath = L_tmpPath;
    L_usedTmp = true;
  }

  int L_rc = emit_yaml_file(L_xmlTree, L_out);
  if (L_out != stdout) {
    fclose(L_out);
  }

  if (L_rc == 0 && L_verify) {
    C_YamlParser L_yamlParser;
    string_t L_yPath(L_writePath);
    int L_yErr = 0;
    C_XmlData *L_yamlTree = L_yamlParser.parse(1, &L_yPath, &L_yErr);
    if (L_yErr != 0 || L_yamlTree == NULL) {
      fprintf(stderr, "xml2yaml: failed to re-parse YAML for '%s'\n",
              L_inPath.c_str());
      L_rc = 1;
    } else if (!trees_equal(L_xmlTree, L_yamlTree, "")) {
      L_rc = 1;
    }
    DELETE_VAR(L_yamlTree);
  }

  if (L_usedTmp) {
    unlink(L_tmpPath);
  }
  DELETE_VAR(L_xmlTree);
  return (L_rc == 0) ? 0 : 1;
}
