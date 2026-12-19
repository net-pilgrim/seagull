#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "m3ua_framing.h"

static void test_defaults_and_wrap(void) {
  T_M3uaConfig cfg = m3ua_default_config() ;
  unsigned char payload[] = { 0x62, 0x05, 0x48, 0x01, 0x01, 0x6c, 0x00 } ;
  unsigned char wire[128] ;
  unsigned char *tcap = NULL ;
  size_t flen, ulen ;

  assert(cfg.m_enabled == 0) ;
  assert(cfg.m_opc == 1u) ;
  assert(cfg.m_dpc == 2u) ;
  assert(cfg.m_called_ssn == 8u) ;
  assert(cfg.m_calling_ssn == 8u) ;

  assert(m3ua_parse_init_args("type=m3ua", &cfg) == 1) ;
  assert(cfg.m_opc == 1u && cfg.m_dpc == 2u &&
         cfg.m_called_ssn == 8u && cfg.m_calling_ssn == 8u) ;

  flen = m3ua_sccp_wrap(payload, sizeof(payload), wire, &cfg) ;
  assert(flen == 36 + sizeof(payload)) ;
  // M3UA Protocol Data OPC (offset 12..15) and DPC (offset 16..19)
  assert(wire[12] == 0x00 && wire[13] == 0x00 && wire[14] == 0x00 && wire[15] == 0x01) ;
  assert(wire[16] == 0x00 && wire[17] == 0x00 && wire[18] == 0x00 && wire[19] == 0x02) ;
  // SCCP called SSN (offset 31) and calling SSN (offset 34)
  assert(wire[31] == 0x08 && wire[34] == 0x08) ;

  ulen = m3ua_sccp_unwrap(wire, flen, &tcap) ;
  assert(ulen == sizeof(payload)) ;
  assert(memcmp(tcap, payload, sizeof(payload)) == 0) ;
}

static void test_custom_and_overrides(void) {
  T_M3uaConfig cfg = m3ua_default_config() ;
  unsigned char payload[] = { 0xaa, 0xbb, 0xcc } ;
  unsigned char wire[128] ;
  unsigned char *tcap = NULL ;
  size_t flen, ulen ;

  assert(m3ua_parse_init_args("type=m3ua;opc=131584;dpc=65792;ssn=10", &cfg) == 1) ;
  assert(cfg.m_opc == 131584u) ;
  assert(cfg.m_dpc == 65792u) ;
  assert(cfg.m_called_ssn == 10u) ;
  assert(cfg.m_calling_ssn == 10u) ;

  // called-ssn / calling-ssn override ssn, and substring keys do not collide
  cfg = m3ua_default_config() ;
  assert(m3ua_parse_init_args(
      "type=m3ua;opc=0;dpc=4294967295;ssn=9;called-ssn=6;calling-ssn=255;",
      &cfg) == 1) ;
  assert(cfg.m_opc == 0u) ;
  assert(cfg.m_dpc == 0xffffffffu) ;
  assert(cfg.m_called_ssn == 6u) ;
  assert(cfg.m_calling_ssn == 255u) ;

  flen = m3ua_sccp_wrap(payload, sizeof(payload), wire, &cfg) ;
  assert(flen == 36 + sizeof(payload)) ;
  assert(wire[12] == 0x00 && wire[13] == 0x00 && wire[14] == 0x00 && wire[15] == 0x00) ;
  assert(wire[16] == 0xff && wire[17] == 0xff && wire[18] == 0xff && wire[19] == 0xff) ;
  assert(wire[31] == 6u && wire[34] == 255u) ;

  ulen = m3ua_sccp_unwrap(wire, flen, &tcap) ;
  assert(ulen == sizeof(payload)) ;
  assert(memcmp(tcap, payload, sizeof(payload)) == 0) ;

  // Preserves distinct existing SSNs when ssn= is not passed
  assert(m3ua_parse_init_args("opc=42", &cfg) == 1) ;
  assert(cfg.m_opc == 42u && cfg.m_called_ssn == 6u && cfg.m_calling_ssn == 255u) ;
}

static void test_invalid_inputs_rejected(void) {
  const char *bad[] = {
    "type=m3ua;opc=",
    "type=m3ua;opc=-1",
    "type=m3ua;opc=+1",
    "type=m3ua;opc=abc",
    "type=m3ua;opc=12x",
    "type=m3ua;opc=4294967296",
    "type=m3ua;dpc=999999999999999999999999",
    "type=m3ua;ssn=256",
    "type=m3ua;called-ssn=256",
    "type=m3ua;calling-ssn=-1",
    "type=m3ua;opc=1;opc=bad"
  } ;
  size_t i ;
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    T_M3uaConfig cfg = m3ua_default_config() ;
    assert(m3ua_parse_init_args(bad[i], &cfg) == 0) ;
    // Failed parse leaves config unchanged
    assert(cfg.m_opc == 1u && cfg.m_dpc == 2u &&
           cfg.m_called_ssn == 8u && cfg.m_calling_ssn == 8u) ;
  }
}

int main(void) {
  test_defaults_and_wrap() ;
  test_custom_and_overrides() ;
  test_invalid_inputs_rejected() ;
  printf("test_m3ua: OK\n") ;
  return 0 ;
}
