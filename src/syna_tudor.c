#include "syna_tudor.h"
#include <fp-device.h>
#include <string.h>

/* Synaptics FS7600 Tudor (06CB:00C0, 00D8, etc.) protocol commands
 * extracted from sp154167.exe (synaWudfBioUsbUwp.dll / tudor_cap_table.bin) */
#define VCSFW_CMD_GET_VERSION   0x01
#define VCSFW_CMD_RESET         0x05
#define VCSFW_CMD_GET_STARTINFO 0x19
#define VCSFW_CMD_LED_EX2       0x39
#define VCSFW_CMD_HW_INFO_GET   0xaf

static inline uint32_t
rd32_le(const uint8_t *p)
{
  return (uint32_t)p[0] |
         ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

gboolean
syna_tudor_probe(SynaUsb *usb, uint16_t pid, SynaTudorInfo *out, GError **error)
{
  g_return_val_if_fail(usb != NULL, FALSE);
  g_return_val_if_fail(out != NULL, FALSE);

  memset(out, 0, sizeof(*out));

  static const uint8_t get_ver_cmd[1] = { VCSFW_CMD_GET_VERSION };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (!syna_usb_cmd(usb, get_ver_cmd, sizeof(get_ver_cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;

  if (!syna_check_status(rsp, rsp_len, "tudor_get_version", error)) {
    g_free(rsp);
    return FALSE;
  }

  /* VCSFW_REPLY_GET_VERSION: 2B status, 4B build_time, 4B build_num,
   * 1B major, 1B minor, 1B target, 1B product, 1B silicon_rev,
   * 1B formal_rel, 1B platform, 1B patch, ... (min 14..38 bytes) */
  if (rsp_len >= 14) {
    out->build_time = rd32_le(rsp + 2);
    out->build_num  = rd32_le(rsp + 6);
    out->fw_major   = rsp[10];
    out->fw_minor   = rsp[11];
    out->target     = rsp[12];
    out->product_id = rsp[13];
  }
  if (rsp_len >= 18) {
    out->silicon_rev = rsp[14];
    out->formal_rel  = rsp[15];
    out->platform    = rsp[16];
    out->patch_level = rsp[17];
  }
  g_free(rsp);
  rsp = NULL;

  /* Target 0x06 / 0x07 or build_num == 0 typically denotes SBL bootloader mode */
  out->in_bootloader = (out->fw_major == 0 || out->build_num == 0);

  /* Query EP0 vendor control 0x14 (TLS session state) */
  uint8_t tls_state = 0;
  if (syna_usb_ctrl_get_tls_state(usb, &tls_state, 1, NULL))
    out->tls_state = tls_state;

  /* Query VCSFW_CMD_GET_STARTINFO if MFW is running (best-effort) */
  static const uint8_t startinfo_cmd[1] = { VCSFW_CMD_GET_STARTINFO };
  if (syna_usb_cmd(usb, startinfo_cmd, sizeof(startinfo_cmd), &rsp, &rsp_len, NULL, NULL)) {
    if (rsp_len >= 10 && syna_rsp_status(rsp, rsp_len) == 0) {
      out->start_type  = rd32_le(rsp + 2);
      out->sanity_code = rd32_le(rsp + 6);
    }
    g_free(rsp);
  }

  g_debug("Tudor probe 06CB:%04x: FW %u.%u build %u (target=0x%02x product=0x%02x tls=0x%02x)",
          pid, out->fw_major, out->fw_minor, out->build_num,
          out->target, out->product_id, out->tls_state);
  return TRUE;
}

gboolean
syna_tudor_open(SynaUsb *usb, uint16_t pid, SynaTudorInfo *info, GError **error)
{
  SynaTudorInfo local;
  if (!info)
    info = &local;

  if (!syna_tudor_probe(usb, pid, info, error))
    return FALSE;

  g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_SUPPORTED,
              "Synaptics FS7600 Tudor sensor (06CB:%04x, FW %u.%u build %u, product 0x%02x, tls_state=0x%02x) "
              "requires Windows/TPM host-bound Tudor TLS pairing certificates that are not yet provisioned for native capture on Linux",
              pid, info->fw_major, info->fw_minor, info->build_num,
              info->product_id, info->tls_state);
  return FALSE;
}

gboolean
syna_tudor_reset(SynaUsb *usb)
{
  static const uint8_t reset_cmd[5] = { VCSFW_CMD_RESET, 0x00, 0x00, 0x00, 0x00 };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_usb_cmd(usb, reset_cmd, sizeof(reset_cmd), &rsp, &rsp_len, NULL, NULL);
  g_free(rsp);
  return ok;
}
