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
 */

#ifndef _M3UA_FRAMING_H_
#define _M3UA_FRAMING_H_

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Minimal M3UA (RFC 4666) + SCCP (ITU UDT) encapsulation used to carry TCAP
// over SCTP as a simulated SIGTRAN stack.
//
//   M3UA common header (8) : ver=1, class=1 (Transfer), type=1 (DATA), length
//   Protocol Data param    : tag=0x0210, len, OPC, DPC, SI=3 (SCCP), NI,MP,SLS
//   SCCP UDT               : type=0x09, class=0, 3 pointers, called/calling
//                            party (route-on-SSN), data = TCAP
//
// OPC, DPC and called/calling SSN are configurable via transport init-args
// (opc, dpc, ssn, called-ssn, calling-ssn) and fall back to the defaults below.
// SCCP UDT carries the data length in one octet, so the TCAP payload must be
// <= 255 bytes (true for the tcap-ip example dialogues).
// ---------------------------------------------------------------------------
#define M3UA_DEFAULT_OPC 1u
#define M3UA_DEFAULT_DPC 2u
#define M3UA_DEFAULT_SSN 0x08   /* MAP */

typedef struct _m3ua_config {
  int           m_enabled     ;
  unsigned int  m_opc         ;
  unsigned int  m_dpc         ;
  unsigned char m_called_ssn  ;
  unsigned char m_calling_ssn ;
} T_M3uaConfig ;

static inline T_M3uaConfig m3ua_default_config(void) {
  T_M3uaConfig L_cfg = {
    0, M3UA_DEFAULT_OPC, M3UA_DEFAULT_DPC, M3UA_DEFAULT_SSN, M3UA_DEFAULT_SSN
  } ;
  return L_cfg ;
}

// Parse an optional semicolon-delimited unsigned integer key=value from
// init-args. Returns 1 if absent or valid (updating *P_out), 0 if present with
// an invalid or out-of-range value.
static inline int m3ua_parse_uint_arg(const char *P_buf,
                                      const char *P_key,
                                      unsigned int P_max,
                                      unsigned int *P_out) {
  size_t L_klen = strlen(P_key) ;
  const char *L_p = P_buf ;
  while ((L_p != NULL) && (*L_p != '\0')) {
    const char *L_sep = strchr(L_p, ';') ;
    size_t L_toklen = (L_sep != NULL) ? (size_t)(L_sep - L_p) : strlen(L_p) ;
    if ((L_toklen > L_klen) &&
        (strncmp(L_p, P_key, L_klen) == 0) &&
        (L_p[L_klen] == '=')) {
      const char *L_val = L_p + L_klen + 1 ;
      size_t L_vlen = L_toklen - L_klen - 1 ;
      char L_num[32] ;
      char *L_end = NULL ;
      unsigned long long L_v ;
      if ((L_vlen == 0) || (L_vlen >= sizeof(L_num)) ||
          (L_val[0] < '0') || (L_val[0] > '9')) {
        return 0 ;
      }
      memcpy(L_num, L_val, L_vlen) ;
      L_num[L_vlen] = '\0' ;
      errno = 0 ;
      L_v = strtoull(L_num, &L_end, 10) ;
      if ((errno != 0) || (L_end == L_num) || (*L_end != '\0') || (L_v > P_max)) {
        return 0 ;
      }
      *P_out = (unsigned int)L_v ;
    }
    L_p = (L_sep != NULL) ? (L_sep + 1) : NULL ;
  }
  return 1 ;
}

// Parse optional M3UA addressing params (opc, dpc, ssn, called-ssn,
// calling-ssn) from init-args into P_cfg. Returns 1 on success, 0 on error
// (leaving P_cfg unchanged).
static inline int m3ua_parse_init_args(const char *P_buf, T_M3uaConfig *P_cfg) {
  unsigned int L_opc         = P_cfg->m_opc ;
  unsigned int L_dpc         = P_cfg->m_dpc ;
  unsigned int L_ssn         = 0x100u ; // sentinel: ssn= not present
  unsigned int L_called_ssn  = P_cfg->m_called_ssn ;
  unsigned int L_calling_ssn = P_cfg->m_calling_ssn ;

  if (!m3ua_parse_uint_arg(P_buf, "opc", 0xffffffffu, &L_opc) ||
      !m3ua_parse_uint_arg(P_buf, "dpc", 0xffffffffu, &L_dpc) ||
      !m3ua_parse_uint_arg(P_buf, "ssn", 255u, &L_ssn)) {
    return 0 ;
  }
  if (L_ssn <= 255u) {
    L_called_ssn  = L_ssn ;
    L_calling_ssn = L_ssn ;
  }
  if (!m3ua_parse_uint_arg(P_buf, "called-ssn", 255u, &L_called_ssn) ||
      !m3ua_parse_uint_arg(P_buf, "calling-ssn", 255u, &L_calling_ssn)) {
    return 0 ;
  }
  P_cfg->m_opc         = L_opc ;
  P_cfg->m_dpc         = L_dpc ;
  P_cfg->m_called_ssn  = (unsigned char)L_called_ssn ;
  P_cfg->m_calling_ssn = (unsigned char)L_calling_ssn ;
  return 1 ;
}

static inline void m3ua_put32(unsigned char *P_p, unsigned int P_v) {
  P_p[0] = (unsigned char)((P_v >> 24) & 0xff) ;
  P_p[1] = (unsigned char)((P_v >> 16) & 0xff) ;
  P_p[2] = (unsigned char)((P_v >>  8) & 0xff) ;
  P_p[3] = (unsigned char)( P_v        & 0xff) ;
}

// Wrap P_len TCAP bytes (<=255) into P_out (must hold P_len + 64). Returns the
// framed length, or 0 if the payload is too large to encapsulate.
static inline size_t m3ua_sccp_wrap(const unsigned char *P_tcap, size_t P_len,
                                    unsigned char *P_out,
                                    const T_M3uaConfig *P_cfg) {
  size_t L_sccp_total ;
  size_t L_pd_val ;
  size_t L_pd_param ;
  size_t L_total ;
  size_t o = 0 ;

  if ((P_len > 255) || (P_cfg == NULL)) return 0 ;

  L_sccp_total = 11 + 1 + P_len ;   // UDT header(11) + data-len(1) + TCAP
  L_pd_val     = 12 + L_sccp_total ; // OPC+DPC+SI+NI+MP+SLS(12) + SCCP
  L_pd_param   = 4 + L_pd_val ;      // param tag+len(4) + value
  L_total      = 8 + L_pd_param ;    // M3UA common header(8) + param

  // M3UA common header
  P_out[o++] = 0x01 ;                        // version
  P_out[o++] = 0x00 ;                        // reserved
  P_out[o++] = 0x01 ;                        // message class = Transfer
  P_out[o++] = 0x01 ;                        // message type  = DATA
  m3ua_put32(&P_out[o], (unsigned int)L_total) ; o += 4 ;
  // Protocol Data parameter (tag 0x0210)
  P_out[o++] = 0x02 ; P_out[o++] = 0x10 ;
  P_out[o++] = (unsigned char)((L_pd_param >> 8) & 0xff) ;
  P_out[o++] = (unsigned char)( L_pd_param       & 0xff) ;
  m3ua_put32(&P_out[o], P_cfg->m_opc) ; o += 4 ;
  m3ua_put32(&P_out[o], P_cfg->m_dpc) ; o += 4 ;
  P_out[o++] = 0x03 ;                         // SI = SCCP
  P_out[o++] = 0x00 ;                         // NI
  P_out[o++] = 0x00 ;                         // MP
  P_out[o++] = 0x00 ;                         // SLS
  // SCCP UDT
  P_out[o++] = 0x09 ;                         // message type = UDT
  P_out[o++] = 0x00 ;                         // protocol class 0
  P_out[o++] = 0x03 ;                         // ptr to called  (octet 2 -> 5)
  P_out[o++] = 0x05 ;                         // ptr to calling (octet 3 -> 8)
  P_out[o++] = 0x07 ;                         // ptr to data    (octet 4 -> 11)
  P_out[o++] = 0x02 ; P_out[o++] = 0x42 ; P_out[o++] = P_cfg->m_called_ssn  ; // called
  P_out[o++] = 0x02 ; P_out[o++] = 0x42 ; P_out[o++] = P_cfg->m_calling_ssn ; // calling
  P_out[o++] = (unsigned char)P_len ;         // SCCP data length
  memcpy(&P_out[o], P_tcap, P_len) ; o += P_len ;
  return o ;
}

// Strip M3UA+SCCP from P_buf (P_len bytes). On success sets *P_tcap to the TCAP
// start inside P_buf and returns its length; returns 0 if malformed.
static inline size_t m3ua_sccp_unwrap(unsigned char *P_buf, size_t P_len,
                                      unsigned char **P_tcap) {
  size_t L_sccp = 24 ;                        // OPC+DPC+SI+NI+MP+SLS after param hdr
  size_t L_data_ptr_pos ;
  size_t L_data_len_pos ;
  size_t L_tcap_len ;
  size_t L_tcap_pos ;

  if (P_len < 12) return 0 ;
  if (P_buf[0] != 0x01 || P_buf[2] != 0x01 || P_buf[3] != 0x01) return 0 ; // M3UA DATA
  if (P_buf[8] != 0x02 || P_buf[9] != 0x10) return 0 ;                     // Protocol Data
  if (P_len < L_sccp + 5) return 0 ;
  if (P_buf[L_sccp] != 0x09) return 0 ;                                    // UDT
  L_data_ptr_pos = L_sccp + 4 ;
  L_data_len_pos = L_data_ptr_pos + P_buf[L_data_ptr_pos] ;
  if (L_data_len_pos >= P_len) return 0 ;
  L_tcap_len = P_buf[L_data_len_pos] ;
  L_tcap_pos = L_data_len_pos + 1 ;
  if (L_tcap_pos + L_tcap_len > P_len) return 0 ;
  *P_tcap = &P_buf[L_tcap_pos] ;
  return L_tcap_len ;
}

#endif // _M3UA_FRAMING_H_
