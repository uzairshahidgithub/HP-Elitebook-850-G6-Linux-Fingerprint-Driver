#pragma once

#include "syna_usb.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct {
  uint32_t build_time;
  uint32_t build_num;
  uint8_t  fw_major;
  uint8_t  fw_minor;
  uint8_t  target;
  uint8_t  product_id;
  uint8_t  silicon_rev;
  uint8_t  formal_rel;
  uint8_t  platform;
  uint8_t  patch_level;
  uint8_t  tls_state;
  gboolean in_bootloader;
  uint32_t start_type;
  uint32_t sanity_code;
} SynaTudorInfo;

gboolean syna_tudor_probe(SynaUsb *usb, uint16_t pid, SynaTudorInfo *out, GError **error);
gboolean syna_tudor_open(SynaUsb *usb, uint16_t pid, SynaTudorInfo *info, GError **error);
gboolean syna_tudor_reset(SynaUsb *usb);
