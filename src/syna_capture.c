#define FP_COMPONENT "synaptics-hp-tod"

#include "syna_capture.h"
#include <fpi-log.h>
#include <fpi-device.h>
#include <openssl/sha.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SYNA_STATE_DIR
#define SYNA_STATE_DIR "/var/lib/synaptics-hp-tod"
#endif

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xff); p[1] = (uint8_t)(v >> 8); }
static inline void wr32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xff); p[1] = (uint8_t)((v >> 8) & 0xff);
  p[2] = (uint8_t)((v >> 16) & 0xff); p[3] = (uint8_t)((v >> 24) & 0xff);
}

static const uint16_t line_update_type1_devices[] = {
  0x00b5, 0x0885, 0x00b3, 0x143b, 0x1055, 0x00e1, 0x08b1, 0x00ea,
  0x00e4, 0x00ed, 0x1825, 0x1ff5, 0x0199, 0x0d51, 0x0969
};

static gboolean
is_line_update_type1(uint16_t t)
{
  for (size_t i = 0; i < G_N_ELEMENTS(line_update_type1_devices); i++) {
    if (line_update_type1_devices[i] == t) return TRUE;
  }
  return FALSE;
}

void
syna_sensor_init(SynaSensor *s, SynaTls *tls, const SynaPidBlobs *blobs,
                 uint16_t vid, uint16_t pid, const char *serial)
{
  memset(s, 0, sizeof(*s));
  s->tls = tls;
  s->blobs = blobs;
  s->vid = vid;
  s->pid = pid;
  s->serial = g_strdup(serial ? serial : "default");
}

void
syna_sensor_clear(SynaSensor *s)
{
  g_clear_pointer(&s->serial, g_free);
  g_clear_pointer(&s->factory_calib_vals, g_free);
  g_clear_pointer(&s->factory_calib_data, g_free);
  g_clear_pointer(&s->calib_data, g_free);
}

gboolean
syna_sensor_get_rom_info(SynaTls *tls, SynaRomInfo *out, GError **error)
{
  uint8_t cmd = 0x01;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (!syna_tls_cmd(tls, &cmd, 1, &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "RomInfo.get", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 18) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short RomInfo reply");
    return FALSE;
  }
  const uint8_t *p = rsp + 2;
  out->timestamp = rd32(p + 0);
  out->build = rd32(p + 4);
  out->major = p[8];
  out->minor = p[9];
  out->product = p[11];
  out->u1 = p[15];
  g_free(rsp);
  return TRUE;
}

gboolean
syna_sensor_reboot(SynaTls *tls)
{
  static const uint8_t cmd[3] = { 0x05, 0x02, 0x00 };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  g_autoptr(GError) err = NULL;
  gboolean ok = syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, &err);
  g_free(rsp);
  return ok;
}

gboolean
syna_sensor_glow_start(SynaTls *tls, GError **error)
{
  static const uint8_t cmd[128] = {
    0x39, 0x20, 0xbf, 0x02, 0x00, 0xff, 0xff, 0x00, 0x00, 0x01, 0x99, 0x00, 0x20, 0x00, 0x00, 0x00,
    0x00, 0x99, 0x99, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x00,
    0x00, 0x00, 0x99, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
  };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "glow_start", error);
  g_free(rsp);
  return ok;
}

gboolean
syna_sensor_glow_end(SynaTls *tls, GError **error)
{
  static const uint8_t cmd[128] = {
    0x39, 0xf4, 0x01, 0x00, 0x00, 0xf4, 0x01, 0x00, 0x00, 0x01, 0xff, 0x00, 0x20, 0x00, 0x00, 0x00,
    0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf4, 0x01, 0x00,
    0x00, 0x00, 0xff, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
  };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "glow_end", error);
  g_free(rsp);
  return ok;
}

/* Timeslot bytecode decoder (exact port of timeslot.py) */
static gboolean
decode_insn(const uint8_t *b, size_t rem, int *opcode, size_t *sz,
            uint32_t *op0, uint32_t *op1, uint32_t *op2)
{
  if (rem == 0) return FALSE;
  uint8_t b0 = b[0];
  *op0 = *op1 = *op2 = 0;

  if (b0 <= 4) {
    *opcode = b0;
    *sz = 1;
    return TRUE;
  } else if (b0 == 5 || b0 == 6) {
    if (rem < 2) return FALSE;
    *opcode = b0;
    *sz = 2;
    *op0 = b[1];
    return TRUE;
  } else if (b0 == 7) {
    if (rem < 2) return FALSE;
    *opcode = 7;
    *sz = 2;
    *op0 = (b[1] == 0) ? 0x100 : b[1];
    return TRUE;
  } else if ((b0 & 0xfe) == 8) {
    if (rem < 2) return FALSE;
    *opcode = 8;
    *sz = 2;
    *op0 = ((uint32_t)(b0 & 1) << 8) | b[1];
    return TRUE;
  } else if ((b0 & 0xfe) == 0x0a) {
    if (rem < 2) return FALSE;
    *opcode = 9;
    *sz = 2;
    *op0 = ((uint32_t)(b0 & 1) << 8) | b[1];
    return TRUE;
  } else if ((b0 & 0xfc) == 0x0c) {
    *opcode = 10;
    *sz = 1;
    *op0 = b0 & 3;
    return TRUE;
  } else if ((b0 & 0xf8) == 0x10) {
    if (rem < 3) return FALSE;
    *opcode = 11;
    *sz = 3;
    *op0 = b0 & 7;
    *op1 = (uint32_t)b[1] << 2;
    *op2 = (b[2] == 0) ? 0x100 : b[2];
    return TRUE;
  } else if ((b0 & 0xe0) == 0x20) {
    *opcode = 12;
    *sz = 1;
    *op0 = b0 & 0x1f;
    return TRUE;
  } else if ((b0 & 0xc0) == 0x40) {
    if (rem < 3) return FALSE;
    *opcode = 13;
    *sz = 3;
    *op0 = (uint32_t)(b0 & 0x3f) * 4 + 0x80002000U;
    *op1 = (uint32_t)b[1] | ((uint32_t)b[2] << 8);
    return TRUE;
  } else if ((b0 & 0xc0) == 0x80) {
    *opcode = 14;
    *sz = 1;
    *op0 = (b0 & 0x38) >> 3;
    *op1 = b0 & 7;
    return TRUE;
  } else if ((b0 & 0xc0) == 0xc0) {
    if (rem < 2) return FALSE;
    *opcode = 15;
    *sz = 2;
    *op0 = (b0 & 0x38) >> 3;
    *op1 = b0 & 7;
    *op2 = (b[1] == 0) ? 0x100 : b[1];
    return TRUE;
  }
  return FALSE;
}

static gboolean
find_nth_insn(const uint8_t *b, size_t len, int target_op, int n, size_t *pc_out)
{
  size_t pc = 0;
  while (pc < len) {
    int op = 0;
    size_t sz = 0;
    uint32_t a = 0, c = 0, d = 0;
    if (!decode_insn(b + pc, len - pc, &op, &sz, &a, &c, &d))
      return FALSE;
    if (op == target_op && --n == 0) {
      *pc_out = pc;
      return TRUE;
    }
    pc += sz;
  }
  return FALSE;
}

static gboolean
find_nth_regwrite(const uint8_t *b, size_t len, uint32_t reg_addr, int n, size_t *pc_out)
{
  size_t pc = 0;
  while (pc < len) {
    int op = 0;
    size_t sz = 0;
    uint32_t a = 0, c = 0, d = 0;
    if (!decode_insn(b + pc, len - pc, &op, &sz, &a, &c, &d))
      return FALSE;
    if (op == 13 && a == reg_addr && --n == 0) {
      *pc_out = pc;
      return TRUE;
    }
    pc += sz;
  }
  return FALSE;
}

static void
patch_timeslot_table(uint8_t *b, size_t len, gboolean inc_address, uint16_t mult)
{
  size_t i = 0;
  while (i + 3 < len) {
    if ((b[i] & 0xf8) == 0x10) {
      if (b[i + 2] > 1) {
        b[i + 2] = (uint8_t)(b[i + 2] * mult);
        if (inc_address)
          b[i + 1] += 1;
      }
      i += 3;
      continue;
    }
    if (b[i] == 0) {
      i += 1;
      continue;
    }
    if (b[i] == 7) {
      i += 2;
      continue;
    }
    break;
  }
}

static void
patch_timeslot_again(SynaSensor *s, uint8_t *b, size_t len)
{
  size_t pc = 0;
  gboolean has_match = FALSE;
  size_t match = 0;

  while (pc < len) {
    int op = 0;
    size_t sz = 0;
    uint32_t a = 0, c = 0, d = 0;
    if (!decode_insn(b + pc, len - pc, &op, &sz, &a, &c, &d))
      break;
    if (op == 1 || op == 2 || op == 4)
      break;
    if (op == 11) {
      match = c;
      has_match = TRUE;
    }
    pc += sz;
  }
  if (!has_match || match >= len)
    return;

  pc = match;
  has_match = FALSE;
  while (pc < len) {
    int op = 0;
    size_t sz = 0;
    uint32_t a = 0, c = 0, d = 0;
    if (!decode_insn(b + pc, len - pc, &op, &sz, &a, &c, &d))
      break;
    if (op == 1 || op == 2 || op == 4)
      break;
    if (op == 13 && a == 0x8000203cU) {
      match = pc;
      has_match = TRUE;
    }
    pc += sz;
  }
  if (!has_match || match + 1 >= len || !s->factory_calib_vals ||
      s->key_calibration_line >= s->factory_calib_vals_len)
    return;

  b[match + 1] = s->factory_calib_vals[s->key_calibration_line];
}

static void
bitpack(const uint8_t *in, size_t len, uint8_t *u_out, uint8_t *m_out,
        uint8_t **packed_out, size_t *packed_len_out)
{
  uint8_t min_v = 255, max_v = 0;
  for (size_t i = 0; i < len; i++) {
    if (in[i] < min_v) min_v = in[i];
    if (in[i] > max_v) max_v = in[i];
  }
  uint32_t diff = (uint32_t)(max_v - min_v);
  uint8_t u = 0;
  while (diff > 0) {
    diff >>= 1;
    u++;
  }
  if (u == 0) u = 1;

  size_t out_bytes = (u * len + 7) / 8;
  uint8_t *out = g_malloc0(out_bytes);
  size_t bit_pos = 0;
  for (size_t i = 0; i < len; i++) {
    uint8_t v = (uint8_t)(in[i] - min_v);
    for (uint8_t b = 0; b < u; b++) {
      if ((v >> b) & 1)
        out[bit_pos >> 3] |= (uint8_t)(1u << (bit_pos & 7));
      bit_pos++;
    }
  }

  *u_out = u;
  *m_out = min_v;
  *packed_out = out;
  *packed_len_out = out_bytes;
}

typedef struct {
  uint16_t key;
  uint8_t *val;
  size_t   len;
} ProgChunk;

static void
append_chunk(GArray *chunks, uint16_t key, const uint8_t *val, size_t len)
{
  ProgChunk c;
  c.key = key;
  c.val = len > 0 ? g_memdup2(val, len) : NULL;
  c.len = len;
  g_array_append_val(chunks, c);
}

static uint8_t *
build_cmd_02(SynaSensor *s, SynaCaptureMode mode, size_t *out_len)
{
  GArray *chunks = g_array_new(FALSE, FALSE, sizeof(ProgChunk));

  /* Split hardcoded capture_prog */
  size_t off = 0;
  while (off + 4 <= s->capture_prog_len) {
    uint16_t k = rd16(s->capture_prog + off);
    uint16_t sz = rd16(s->capture_prog + off + 2);
    off += 4;
    if (off + sz > s->capture_prog_len)
      break;
    append_chunk(chunks, k, s->capture_prog + off, sz);
    off += sz;
  }

  uint8_t *tst = NULL;
  size_t tst_len = 0;

  if (is_line_update_type1(s->profile_type)) {
    for (guint i = 0; i < chunks->len; i++) {
      ProgChunk *c = &g_array_index(chunks, ProgChunk, i);
      if (c->key == 0x34 && c->len > s->type_info->line_width) {
        patch_timeslot_table(c->val, c->len, TRUE, s->type_info->repeat_multiplier);
        if (mode != SYNA_CAPTURE_CALIBRATE)
          patch_timeslot_again(s, c->val, c->len);

        /* Prepend key_line (line_width bytes) replacing first line_width bytes */
        size_t lw = s->type_info->line_width;
        if (s->calib_data && s->calib_data_len > 0) {
          size_t bpcl = s->calib_data_len / s->type_info->lines_per_calibration_data;
          size_t key_off = 8 + bpcl * s->key_calibration_line;
          if (key_off + lw <= s->calib_data_len) {
            for (size_t j = 0; j < lw; j++) {
              uint8_t v = s->calib_data[key_off + j];
              c->val[j] = (v == 5) ? 4 : v;
            }
          } else {
            memset(c->val, 0, lw);
          }
        } else {
          memset(c->val, 0, lw);
        }
        tst = c->val;
        tst_len = c->len;
      }
    }

    append_chunk(chunks, 0x17, NULL, 0);

    if (mode == SYNA_CAPTURE_IDENTIFY) {
      static const uint8_t f4e[40] = {
        0xfb,0xb2,0x0f,0x00,0x00,0x00,0x0f,0x00,0x30,0x00,0x00,0x00,0x87,0x00,0x02,0x00,
        0x67,0x00,0x0a,0x00,0x01,0x80,0x00,0x00,0x0a,0x02,0x00,0x00,0x0b,0x19,0x00,0x00,
        0x88,0x13,0xb8,0x0b,0x01,0x09,0x10,0x00
      };
      static const uint8_t f2e[28] = {
        0x02,0x00,0x18,0x00,0x02,0x00,0x00,0x00,0x70,0x00,0x70,0x00,0x4d,0x01,0x00,0x00,
        0xa0,0x00,0x8c,0x00,0x3c,0x32,0x32,0x1e,0x3c,0x0a,0x02,0x02
      };
      append_chunk(chunks, 0x4e, f4e, sizeof(f4e));
      append_chunk(chunks, 0x2e, f2e, sizeof(f2e));
    } else if (mode == SYNA_CAPTURE_ENROLL) {
      static const uint8_t f26[40] = {
        0xfb,0xb2,0x0f,0x00,0x00,0x00,0x0f,0x00,0x30,0x00,0x00,0x00,0x87,0x00,0x02,0x00,
        0x67,0x00,0x0a,0x00,0x01,0x80,0x00,0x00,0x0a,0x02,0x00,0x00,0x0b,0x19,0x00,0x00,
        0x50,0xc3,0x60,0xea,0x01,0x09,0x10,0x00
      };
      static const uint8_t f2e[28] = {
        0x02,0x00,0x18,0x00,0x23,0x00,0x00,0x00,0x70,0x00,0x70,0x00,0x4d,0x01,0x00,0x00,
        0xa0,0x00,0x8c,0x00,0x3c,0x32,0x32,0x1e,0x3c,0x0a,0x02,0x02
      };
      append_chunk(chunks, 0x26, f26, sizeof(f26));
      append_chunk(chunks, 0x2e, f2e, sizeof(f2e));
    }

    uint8_t interleave[4] = { 1, 0, 0, 0 };
    append_chunk(chunks, 0x44, interleave, 4);

    typedef struct {
      uint32_t mask;
      uint32_t flags;
      uint8_t  v0, v1;
      uint16_t v2;
      uint8_t *data;
      size_t   len;
    } LineUpd;

    GArray *lines = g_array_new(FALSE, TRUE, sizeof(LineUpd));
    uint32_t cnt = 2;
    size_t pc = 0;

    if (tst && find_nth_insn(tst, tst_len, 6, 2, &pc)) {
      LineUpd l = {0};
      l.mask = 0xff;
      l.flags = (uint32_t)((pc + 1) | (cnt << 20) | 0x7000000U);
      size_t pad = s->type_info->calibration_blob_len % 4;
      size_t plen = s->type_info->calibration_blob_len + (pad ? 4 - pad : 0);
      l.data = g_malloc0(plen);
      memcpy(l.data, s->type_info->calibration_blob, s->type_info->calibration_blob_len);
      l.len = plen;
      l.v0 = 0x0f;
      g_array_append_val(lines, l);
      cnt++;
    }

    if (tst && s->factory_calib_vals && find_nth_regwrite(tst, tst_len, 0x8000203cU, 1, &pc)) {
      LineUpd l = {0};
      l.mask = 0xff;
      l.flags = (uint32_t)((pc + 1) | (cnt << 20) | 0x7000000U);
      uint8_t u = 0, m = 0;
      uint8_t *pk = NULL;
      size_t pk_len = 0;
      bitpack(s->factory_calib_vals, s->factory_calib_vals_len, &u, &m, &pk, &pk_len);
      size_t pad = pk_len % 4;
      l.len = pk_len + (pad ? 4 - pad : 0);
      l.data = g_malloc0(l.len);
      memcpy(l.data, pk, pk_len);
      g_free(pk);
      l.v0 = (uint8_t)((u - 1) | 8);
      l.v1 = m;
      g_array_append_val(lines, l);
      cnt++;
    }

    if (s->calib_data && s->calib_data_len > 0) {
      size_t bpcl = s->calib_data_len / s->type_info->lines_per_calibration_data;
      for (size_t i = 0; i < 112; i += 4) {
        LineUpd l = {0};
        l.mask = 0xffffffffU;
        l.flags = (uint32_t)(i | (0x85U << 24));
        l.len = 112 * 4;
        l.data = g_malloc0(l.len);
        for (size_t j = 0; j < 112; j++) {
          size_t p = 8 + j * bpcl + i;
          if (p + 4 <= s->calib_data_len)
            memcpy(l.data + j * 4, s->calib_data + p, 4);
        }
        g_array_append_val(lines, l);
      }
    }

    GByteArray *lu = g_byte_array_new();
    uint8_t nbuf[4];
    wr32(nbuf, lines->len);
    g_byte_array_append(lu, nbuf, 4);
    for (guint i = 0; i < lines->len; i++) {
      LineUpd *l = &g_array_index(lines, LineUpd, i);
      uint8_t lh[8];
      wr32(lh, l->mask);
      wr32(lh + 4, l->flags);
      g_byte_array_append(lu, lh, 8);
    }
    for (guint i = 0; i < lines->len; i++) {
      LineUpd *l = &g_array_index(lines, LineUpd, i);
      if (((l->flags & 0x00f00000U) >> 20) <= 1)
        g_byte_array_append(lu, l->data, (guint)l->len);
    }
    append_chunk(chunks, 0x30, lu->data, lu->len);
    g_byte_array_free(lu, TRUE);

    GByteArray *lut = g_byte_array_new();
    for (guint i = 0; i < lines->len; i++) {
      LineUpd *l = &g_array_index(lines, LineUpd, i);
      if (((l->flags & 0x00f00000U) >> 20) > 1) {
        uint8_t th[4] = { l->v0, l->v1, (uint8_t)(l->v2 & 0xff), (uint8_t)(l->v2 >> 8) };
        g_byte_array_append(lut, th, 4);
        g_byte_array_append(lut, l->data, (guint)l->len);
      }
      g_free(l->data);
    }
    append_chunk(chunks, 0x43, lut->data, lut->len);
    g_byte_array_free(lut, TRUE);
    g_array_free(lines, TRUE);
  } else {
    /* line_update_type_2 */
    for (guint i = 0; i < chunks->len; i++) {
      ProgChunk *c = &g_array_index(chunks, ProgChunk, i);
      if (c->key == 0x34) {
        patch_timeslot_table(c->val, c->len, TRUE, s->type_info->repeat_multiplier);
        if (mode != SYNA_CAPTURE_CALIBRATE)
          patch_timeslot_again(s, c->val, c->len);
        tst = c->val;
        tst_len = c->len;
      }
    }
    append_chunk(chunks, 0x17, NULL, 0);
    if (mode == SYNA_CAPTURE_IDENTIFY) {
      static const uint8_t f4e[40] = {
        0xfb,0xb2,0x0f,0x00,0x00,0x00,0x0f,0x00,0x30,0x00,0x00,0x00,0x60,0x01,0x02,0x00,
        0x40,0x01,0x0a,0x00,0x01,0x80,0x00,0x00,0x0a,0x02,0x00,0x00,0x0b,0x19,0x00,0x00,
        0x88,0x13,0xb8,0x0b,0x01,0x09,0x10,0x00
      };
      static const uint8_t f2e[28] = {
        0x02,0x00,0x18,0x00,0x02,0x00,0x00,0x00,0x90,0x00,0x90,0x00,0x4d,0x01,0x00,0x00,
        0x90,0x01,0x7c,0x01,0x3c,0x32,0x32,0x32,0x64,0x0a,0x02,0x01
      };
      append_chunk(chunks, 0x4e, f4e, sizeof(f4e));
      append_chunk(chunks, 0x2e, f2e, sizeof(f2e));
    } else if (mode == SYNA_CAPTURE_ENROLL) {
      static const uint8_t f26[40] = {
        0xfb,0xb2,0x0f,0x00,0x00,0x00,0x0f,0x00,0x30,0x00,0x00,0x00,0x60,0x01,0x02,0x00,
        0x40,0x01,0x0a,0x00,0x01,0x80,0x00,0x00,0x0a,0x02,0x00,0x00,0x0b,0x19,0x00,0x00,
        0x50,0xc3,0x60,0xea,0x01,0x09,0x10,0x00
      };
      static const uint8_t f2e[28] = {
        0x02,0x00,0x18,0x00,0x23,0x00,0x00,0x00,0x90,0x00,0x90,0x00,0x4d,0x01,0x00,0x00,
        0x90,0x01,0x7c,0x01,0x3c,0x32,0x32,0x32,0x64,0x0a,0x02,0x01
      };
      append_chunk(chunks, 0x26, f26, sizeof(f26));
      append_chunk(chunks, 0x2e, f2e, sizeof(f2e));
    }

    typedef struct { uint32_t mask, flags; const uint8_t *src; size_t raw_len, padded_len; } L2;
    L2 ls[3];
    size_t lcnt = 0;
    size_t pc = 0;
    if (tst && find_nth_insn(tst, tst_len, 6, 2, &pc)) {
      ls[lcnt].mask = 0xff; ls[lcnt].flags = (uint32_t)((pc + 1) | 0x3000000U);
      ls[lcnt].src = s->type_info->calibration_blob; ls[lcnt].raw_len = s->type_info->calibration_blob_len;
      ls[lcnt].padded_len = (ls[lcnt].raw_len + 3) & ~3U; lcnt++;
    }
    if (tst && s->factory_calib_data && find_nth_regwrite(tst, tst_len, 0x800020fcU, 1, &pc)) {
      ls[lcnt].mask = 0xff; ls[lcnt].flags = (uint32_t)((pc + 1) | 0x3000000U);
      ls[lcnt].src = s->factory_calib_data; ls[lcnt].raw_len = s->factory_calib_data_len;
      ls[lcnt].padded_len = (ls[lcnt].raw_len + 3) & ~3U; lcnt++;
    }
    if (tst && s->factory_calib_vals && find_nth_regwrite(tst, tst_len, 0x8000203cU, 1, &pc)) {
      ls[lcnt].mask = 0xff; ls[lcnt].flags = (uint32_t)((pc + 1) | 0x3000000U);
      ls[lcnt].src = s->factory_calib_vals; ls[lcnt].raw_len = s->factory_calib_vals_len;
      ls[lcnt].padded_len = (ls[lcnt].raw_len + 3) & ~3U; lcnt++;
    }
    GByteArray *lu = g_byte_array_new();
    uint8_t nbuf[4]; wr32(nbuf, (uint32_t)lcnt); g_byte_array_append(lu, nbuf, 4);
    for (size_t i = 0; i < lcnt; i++) {
      uint8_t lh[8]; wr32(lh, ls[i].mask); wr32(lh + 4, ls[i].flags);
      g_byte_array_append(lu, lh, 8);
    }
    for (size_t i = 0; i < lcnt; i++) {
      uint8_t *tmp = g_malloc0(ls[i].padded_len);
      memcpy(tmp, ls[i].src, ls[i].raw_len);
      g_byte_array_append(lu, tmp, (guint)ls[i].padded_len);
      g_free(tmp);
    }
    append_chunk(chunks, 0x30, lu->data, lu->len);
    g_byte_array_free(lu, TRUE);
  }

  uint16_t req_lines = (mode == SYNA_CAPTURE_CALIBRATE)
                         ? (uint16_t)(s->calibration_frames * s->lines_per_frame + 1)
                         : 0;

  GByteArray *cmd = g_byte_array_new();
  uint8_t hdr5[5] = { 0x02, 0, 0, 0, 0 };
  wr16(hdr5 + 1, s->bytes_per_line);
  wr16(hdr5 + 3, req_lines);
  g_byte_array_append(cmd, hdr5, 5);

  for (guint i = 0; i < chunks->len; i++) {
    ProgChunk *c = &g_array_index(chunks, ProgChunk, i);
    uint8_t ch[4];
    wr16(ch + 0, c->key);
    wr16(ch + 2, (uint16_t)c->len);
    g_byte_array_append(cmd, ch, 4);
    if (c->len > 0)
      g_byte_array_append(cmd, c->val, (guint)c->len);
    g_free(c->val);
  }
  g_array_free(chunks, TRUE);

  *out_len = cmd->len;
  return g_byte_array_free(cmd, FALSE);
}

static uint8_t *
average_frames(SynaSensor *s, const uint8_t *raw, size_t raw_len, size_t *out_len)
{
  size_t frame_size = (size_t)s->lines_per_frame * s->bytes_per_line;
  size_t lpcd = s->type_info->lines_per_calibration_data;
  size_t interleave = s->lines_per_frame / lpcd;
  size_t input_frames = s->calibration_frames;

  uint8_t *frame = g_malloc0(frame_size);
  if (interleave > 1) {
    size_t base = (input_frames > 1) ? frame_size : 0;
    if (base + frame_size > raw_len) {
      *out_len = frame_size;
      return frame;
    }
    size_t group_sz = interleave * s->bytes_per_line;
    size_t ngroups = frame_size / group_sz;
    uint8_t *out = g_malloc0(ngroups * s->bytes_per_line);
    for (size_t g = 0; g < ngroups; g++) {
      for (size_t col = 0; col < s->bytes_per_line; col++) {
        uint32_t sum = 0;
        for (size_t r = 0; r < interleave; r++)
          sum += raw[base + g * group_sz + r * s->bytes_per_line + col];
        out[g * s->bytes_per_line + col] = (uint8_t)(sum / interleave);
      }
    }
    g_free(frame);
    *out_len = ngroups * s->bytes_per_line;
    return out;
  } else {
    size_t base = (input_frames > 1) ? frame_size * 2 : 0;
    size_t used = (input_frames > 1) ? (input_frames - 2) : input_frames;
    if (used == 0) used = 1;
    for (size_t pos = 0; pos < frame_size; pos++) {
      uint32_t sum = 0;
      for (size_t f = 0; f < used; f++) {
        if (base + f * frame_size + pos < raw_len)
          sum += raw[base + f * frame_size + pos];
      }
      frame[pos] = (uint8_t)(sum / used);
    }
    *out_len = frame_size;
    return frame;
  }
}

static uint8_t
clip_i32(int32_t x)
{
  if (x < -128) x = -128;
  if (x > 127) x = 127;
  return (uint8_t)(x & 0xff);
}

static void
process_calibration_results(SynaSensor *s, const uint8_t *cooked, size_t len)
{
  uint8_t *scaled = g_memdup2(cooked, len);
  size_t bpl = s->bytes_per_line;
  for (size_t off = 0; off + bpl <= len; off += bpl) {
    for (size_t j = 8; j < bpl; j++) {
      int32_t x = (int32_t)scaled[off + j] - 0x80;
      x = (x * 10) / 0x22;
      scaled[off + j] = clip_i32(x);
    }
  }

  if (s->calib_data && s->calib_data_len == len) {
    for (size_t off = 0; off + bpl <= len; off += bpl) {
      for (size_t j = 8; j < bpl; j++) {
        int8_t l = (int8_t)s->calib_data[off + j];
        int8_t r = (int8_t)scaled[off + j];
        s->calib_data[off + j] = clip_i32((int32_t)l + (int32_t)r);
      }
    }
    g_free(scaled);
  } else {
    g_free(s->calib_data);
    s->calib_data = scaled;
    s->calib_data_len = len;
  }
}

static gchar *
calib_cache_path(SynaSensor *s)
{
  const char *dir = SYNA_STATE_DIR;
  if (g_mkdir_with_parents(dir, 0700) != 0 || g_access(dir, W_OK) != 0)
    dir = g_get_user_cache_dir();

  g_autofree gchar *safe_serial = g_strdup(s->serial ? s->serial : "default");
  g_strcanon(safe_serial, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-", '_');
  return g_strdup_printf("%s/calib-%04x-%04x-%s.bin", dir, s->vid, s->pid, safe_serial);
}

static gboolean
check_clean_slate(SynaSensor *s)
{
  uint8_t *hdr = NULL;
  size_t hdr_len = 0;
  g_autoptr(GError) err = NULL;

  if (!syna_flash_read(s->tls, 6, 0, 0x44, &hdr, &hdr_len, &err)) {
    fp_dbg("check_clean_slate read_flash(6) failed: %s", err ? err->message : "");
    return FALSE;
  }
  if (hdr_len < 0x44) {
    g_free(hdr);
    return FALSE;
  }

  uint16_t magic = rd16(hdr);
  uint16_t len = rd16(hdr + 2);
  if (magic != 0x5002) {
    g_free(hdr);
    return FALSE;
  }
  for (size_t i = 36; i < 68; i++) {
    if (hdr[i] != 0) {
      g_free(hdr);
      return FALSE;
    }
  }
  uint8_t expected[32];
  memcpy(expected, hdr + 4, 32);
  g_free(hdr);

  uint8_t *img = NULL;
  size_t img_len = 0;
  if (!syna_flash_read_all(s->tls, 6, 0x44, len, &img, &img_len, &err))
    return FALSE;

  uint8_t digest[32];
  SHA256(img, img_len, digest);
  g_free(img);
  return memcmp(digest, expected, 32) == 0;
}

static gboolean
calibrate_sensor(SynaSensor *s, GError **error)
{
  g_autofree gchar *cpath = calib_cache_path(s);
  gsize clen = 0;
  gchar *cdata = NULL;

  if (g_file_get_contents(cpath, &cdata, &clen, NULL) && clen > 0) {
    s->calib_data = (uint8_t *)cdata;
    s->calib_data_len = clen;
    if (check_clean_slate(s)) {
      fp_dbg("Loaded cached calibration (%zu bytes) matching flash partition 6", clen);
      return TRUE;
    }
    g_clear_pointer(&s->calib_data, g_free);
    s->calib_data_len = 0;
  }

  for (uint16_t i = 0; i < s->calibration_iterations; i++) {
    size_t cmd_len = 0;
    uint8_t *cmd = build_cmd_02(s, SYNA_CAPTURE_CALIBRATE, &cmd_len);
    uint8_t *rsp = NULL, *frame = NULL;
    size_t rsp_len = 0, frame_len = 0;
    gboolean ok = syna_tls_cmd(s->tls, cmd, cmd_len, &rsp, &rsp_len, NULL, error);
    g_free(cmd);
    if (!ok) return FALSE;
    ok = syna_check_status(rsp, rsp_len, "calibrate", error);
    g_free(rsp);
    if (!ok) return FALSE;
    if (!syna_usb_read_frame(s->tls->usb, &frame, &frame_len, NULL, error))
      return FALSE;
    size_t avg_len = 0;
    uint8_t *avg = average_frames(s, frame, frame_len, &avg_len);
    g_free(frame);
    process_calibration_results(s, avg, avg_len);
    g_free(avg);
  }

  /* Clean slate blank frame */
  size_t cmd_len = 0;
  uint8_t *cmd = build_cmd_02(s, SYNA_CAPTURE_CALIBRATE, &cmd_len);
  uint8_t *rsp = NULL, *frame = NULL;
  size_t rsp_len = 0, frame_len = 0;
  gboolean ok = syna_tls_cmd(s->tls, cmd, cmd_len, &rsp, &rsp_len, NULL, error);
  g_free(cmd);
  if (!ok) return FALSE;
  ok = syna_check_status(rsp, rsp_len, "calibrate_blank", error);
  g_free(rsp);
  if (!ok) return FALSE;
  if (!syna_usb_read_frame(s->tls->usb, &frame, &frame_len, NULL, error))
    return FALSE;

  size_t cs_len = 0;
  uint8_t *cs_raw = average_frames(s, frame, frame_len, &cs_len);
  g_free(frame);

  size_t inner_len = 2 + cs_len + 2;
  uint8_t *inner = g_malloc0(inner_len);
  wr16(inner, (uint16_t)cs_len);
  memcpy(inner + 2, cs_raw, cs_len);
  g_free(cs_raw);

  size_t total_len = 4 + 32 + 32 + inner_len;
  uint8_t *cs_blob = g_malloc0(total_len);
  wr16(cs_blob + 0, 0x5002);
  wr16(cs_blob + 2, (uint16_t)inner_len);
  SHA256(inner, inner_len, cs_blob + 4);
  memcpy(cs_blob + 68, inner, inner_len);
  g_free(inner);

  /* Persist clean slate to partition 6 if changed */
  uint8_t *cur_hdr = NULL;
  size_t cur_hdr_len = 0;
  gboolean need_write = TRUE;
  if (syna_flash_read(s->tls, 6, 0, 0x44, &cur_hdr, &cur_hdr_len, NULL)) {
    if (cur_hdr_len == 0x44 && memcmp(cur_hdr, cs_blob, 0x44) == 0)
      need_write = FALSE;
    g_free(cur_hdr);
  }
  if (need_write) {
    uint8_t probe_ff[0x44];
    memset(probe_ff, 0xff, sizeof(probe_ff));
    if (syna_flash_read(s->tls, 6, 0, 0x44, &cur_hdr, &cur_hdr_len, NULL)) {
      if (cur_hdr_len == 0x44 && memcmp(cur_hdr, probe_ff, 0x44) != 0)
        syna_flash_erase(s->tls, s->blobs, 6, NULL);
      g_free(cur_hdr);
    }
    if (!syna_flash_write_all(s->tls, s->blobs, 6, 0, cs_blob, total_len, error)) {
      g_free(cs_blob);
      return FALSE;
    }
  }
  g_free(cs_blob);

  if (s->calib_data && s->calib_data_len > 0)
    g_file_set_contents(cpath, (const gchar *)s->calib_data, (gssize)s->calib_data_len, NULL);

  return TRUE;
}

gboolean
syna_sensor_open(SynaSensor *s, GError **error)
{
  /* 1. Identify sensor (0x75) */
  uint8_t id_cmd = 0x75;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(s->tls, &id_cmd, 1, &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "identify_sensor", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 10) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short identify_sensor reply");
    return FALSE;
  }
  uint32_t zeroes = rd32(rsp + 2);
  uint16_t minor = rd16(rsp + 6);
  uint16_t major = rd16(rsp + 8);
  g_free(rsp);
  if (zeroes != 0) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Unexpected identify_sensor zeroes");
    return FALSE;
  }

  const SynaDeviceInfo *di = syna_lookup_device_info(major, minor);
  if (!di) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_SUPPORTED,
                "Unknown sensor major=0x%04x minor=0x%04x", major, minor);
    return FALSE;
  }

  s->real_device_type = di->type;
  s->profile_type = di->type;
  g_strlcpy(s->device_name, di->name, sizeof(s->device_name));
  g_strstrip(s->device_name);

  if (di->type == 0x0d51 || di->type == 0x0969) {
    s->profile_type = 0x0199;
  } else if (di->type == 0x0199 &&
             (strstr(di->name, "FM-3439") || strstr(di->name, "FM- 154") || strstr(di->name, "FM-154"))) {
    s->real_device_type = 0x0969;
  }

  s->type_info = syna_lookup_sensor_type(s->profile_type);
  if (!s->type_info) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_SUPPORTED,
                "Unsupported sensor profile 0x%04x", s->profile_type);
    return FALSE;
  }

  if (s->profile_type == 0x0199) {
    s->key_calibration_line = 0x38;
    s->calibration_frames = 3;
    s->calibration_iterations = 3;
  } else if (s->profile_type == 0x00db) {
    s->key_calibration_line = 0x48;
    s->calibration_frames = 6;
    s->calibration_iterations = 0;
  } else {
    s->key_calibration_line = 0x38;
    s->calibration_frames = 3;
    s->calibration_iterations = 3;
  }

  if (!syna_sensor_get_rom_info(s->tls, &s->rom_info, error))
    return FALSE;

  s->capture_prog = syna_lookup_capture_prog(s->rom_info.major, s->rom_info.minor,
                                            (uint16_t)s->rom_info.build, s->rom_info.u1,
                                            s->profile_type, 0x18, 0x19,
                                            &s->capture_prog_len);
  if (!s->capture_prog) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_SUPPORTED,
                "No capture program for ROM %u.%u type 0x%04x",
                s->rom_info.major, s->rom_info.minor, s->profile_type);
    return FALSE;
  }

  /* Find chunk 0x2f for lines_2d */
  uint32_t lines_2d = 0;
  size_t off = 0;
  while (off + 4 <= s->capture_prog_len) {
    uint16_t k = rd16(s->capture_prog + off);
    uint16_t sz = rd16(s->capture_prog + off + 2);
    off += 4;
    if (k == 0x2f && sz >= 4 && off + 4 <= s->capture_prog_len) {
      lines_2d = rd32(s->capture_prog + off);
      break;
    }
    off += sz;
  }
  s->lines_per_frame = (uint16_t)(lines_2d * s->type_info->repeat_multiplier);
  s->bytes_per_line = s->type_info->bytes_per_line;

  /* Get factory bits (0x6f, tag=0x0e00) */
  uint8_t fb_cmd[9] = { 0x6f, 0x00, 0x0e, 0, 0, 0, 0, 0, 0 };
  rsp = NULL; rsp_len = 0;
  if (!syna_tls_cmd(s->tls, fb_cmd, sizeof(fb_cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "get_factory_bits", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 10) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short factory_bits");
    return FALSE;
  }
  uint32_t entries = rd32(rsp + 6);
  const uint8_t *fp = rsp + 10;
  size_t rem = rsp_len - 10;
  for (uint32_t i = 0; i < entries && rem >= 12; i++) {
    uint16_t l = rd16(fp + 4);
    uint16_t subtag = rd16(fp + 8);
    fp += 12; rem -= 12;
    if (l > rem) break;
    if (subtag == 3 && l > 4) {
      g_free(s->factory_calib_vals);
      s->factory_calib_vals = g_memdup2(fp + 4, l - 4);
      s->factory_calib_vals_len = l - 4;
    } else if (subtag == 7 && l > 4) {
      g_free(s->factory_calib_data);
      s->factory_calib_data = g_memdup2(fp + 4, l - 4);
      s->factory_calib_data_len = l - 4;
    }
    fp += l; rem -= l;
  }
  g_free(rsp);

  return calibrate_sensor(s, error);
}

static void
stop_capture_cmd(SynaTls *tls)
{
  uint8_t stop_cmd = 0x04;
  uint8_t *srsp = NULL;
  size_t srsp_len = 0;

  syna_tls_cmd(tls, &stop_cmd, 1, &srsp, &srsp_len, NULL, NULL);
  g_free(srsp);
}

gboolean
syna_sensor_capture(SynaSensor *s, SynaCaptureMode mode,
                    SynaFingerStatusCallback status_callback,
                    gpointer status_user_data,
                    gboolean *retry_needed, GCancellable *cancellable,
                    GError **error)
{
  *retry_needed = FALSE;

  while (TRUE) {
    if (cancellable && g_cancellable_set_error_if_cancelled(cancellable, error))
      return FALSE;

    if (status_callback)
      status_callback(FALSE, status_user_data);

    size_t cmd_len = 0;
    uint8_t *cmd = build_cmd_02(s, mode, &cmd_len);
    uint8_t *rsp = NULL;
    size_t rsp_len = 0;

    gboolean ok = syna_tls_cmd(s->tls, cmd, cmd_len, &rsp, &rsp_len, cancellable, error);
    g_free(cmd);
    if (!ok)
      return FALSE;

    ok = syna_check_status(rsp, rsp_len, "capture_start", error);
    g_free(rsp);
    rsp = NULL;
    if (!ok)
      return FALSE;

    uint8_t ibuf[1024];
    size_t ilen = 0;

    /* Wait start ack (b[0] == 0) */
    if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, error))
      goto attempt_fail;
    if (ilen < 1 || ibuf[0] != 0) {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                  "Unexpected start interrupt 0x%02x", ilen ? ibuf[0] : 0xff);
      goto attempt_fail;
    }

    /* Wait for finger (0x02, or 0x03 directly on 0xd51/0x969) */
    gboolean have_saved = FALSE;
    while (TRUE) {
      if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, error))
        goto attempt_fail;
      if (ilen >= 1 && ibuf[0] == 2) {
        if (status_callback)
          status_callback(TRUE, status_user_data);
        break;
      }
      if (ilen >= 1 && ibuf[0] == 3 &&
          (s->real_device_type == 0x0d51 || s->real_device_type == 0x0969)) {
        if (status_callback)
          status_callback(TRUE, status_user_data);
        have_saved = TRUE;
        break;
      }
    }

    /* Wait capture complete (b[0] == 3 && (b[2] & 4)) */
    while (TRUE) {
      if (!have_saved) {
        if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, error))
          goto attempt_fail;
      }
      have_saved = FALSE;
      if (ilen < 3 || ibuf[0] != 3) {
        fp_dbg("Unexpected capture interrupt 0x%02x (len=%zu); requesting retry",
               ilen ? ibuf[0] : 0xff, ilen);
        stop_capture_cmd(s->tls);
        syna_usb_drain_int(s->tls->usb, 20);
        *retry_needed = TRUE;
        if (status_callback)
          status_callback(FALSE, status_user_data);
        return TRUE;
      }
      if (ibuf[2] & 4)
        break;
    }

    /* get_prg_status2: 51 00 20 00 00 */
    static const uint8_t prg2[5] = { 0x51, 0x00, 0x20, 0x00, 0x00 };
    if (!syna_tls_cmd(s->tls, prg2, sizeof(prg2), &rsp, &rsp_len, NULL, error))
      goto attempt_fail;

    /* Sensor returns 0x0007 when the hardware capture poll window expires without a finger. */
    uint16_t prg_status = syna_rsp_status(rsp, rsp_len);
    if (prg_status == 0x0007) {
      g_free(rsp);
      stop_capture_cmd(s->tls);
      if (s->real_device_type == 0x0d51 || s->real_device_type == 0x0969) {
        /* These readers return 0x0007 after a completed touch event when no usable
         * sample was produced. Ask for a new placement instead of hiding the touch
         * inside another capture attempt. */
        fp_warn("Touch scan rejected by the sensor (status 0x0007); requesting a fresh touch");
        if (status_callback)
          status_callback(FALSE, status_user_data);
        *retry_needed = TRUE;
        return TRUE;
      }
      fp_dbg("Capture poll window expired with no finger (0x0007); re-arming");
      continue;
    }

    if (prg_status != 0) {
      fp_warn("Capture aborted with sensor status 0x%04x; requesting retry", prg_status);
      g_free(rsp);
      stop_capture_cmd(s->tls);
      syna_usb_drain_int(s->tls->usb, 20);
      *retry_needed = TRUE;
      if (status_callback)
        status_callback(FALSE, status_user_data);
      return TRUE;
    }
    if (rsp_len >= 6) {
      uint32_t body_len = rd32(rsp + 2);
      if (body_len < 12 || (gsize)rsp_len < (gsize)6 + body_len) {
        fp_warn("Capture metadata was truncated (reply=%zu bytes, body=%u bytes); requesting a retry",
                rsp_len, body_len);
        *retry_needed = TRUE;
      } else {
        uint32_t scan_err = rd32(rsp + 14);
        if (scan_err != 0) {
          fp_warn("Touch scan rejected by the sensor (quality code 0x%08x); requesting a fresh touch",
                  scan_err);
          *retry_needed = TRUE;
        }
      }
    } else {
      fp_warn("Capture metadata reply was too short (%zu bytes); requesting a retry", rsp_len);
      *retry_needed = TRUE;
    }
    g_free(rsp);

    stop_capture_cmd(s->tls);
    if (status_callback)
      status_callback(FALSE, status_user_data);
    return TRUE;

attempt_fail:
    stop_capture_cmd(s->tls);
    if (status_callback)
      status_callback(FALSE, status_user_data);
    return FALSE;
  }
}

gboolean
syna_sensor_match(SynaSensor *s,
                  SynaMatchOutcome *outcome,
                  uint32_t *usrid_out, uint16_t *subtype_out,
                  GCancellable *cancellable, GError **error)
{
  *outcome = SYNA_MATCH_NO_MATCH;
  if (usrid_out) *usrid_out = 0;
  if (subtype_out) *subtype_out = 0;

  /* 0x5e 02 ff 0000 0000 0100 0000 0000 */
  static const uint8_t match_cmd[13] = {
    0x5e, 0x02, 0xff, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00
  };
  static const uint8_t cleanup_cmd[5] = { 0x62, 0x00, 0x00, 0x00, 0x00 };

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(s->tls, match_cmd, sizeof(match_cmd), &rsp, &rsp_len, cancellable, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "match_finger", error)) {
    g_free(rsp);
    goto finish_cleanup;
  }
  g_free(rsp);

  uint8_t ibuf[1024];
  size_t ilen = 0;
  if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, error))
    goto finish_cleanup;

  if (ilen >= 1 && (ibuf[0] == 5 ||
      (ibuf[0] == 4 && ilen >= 5 &&
       ibuf[1] == 0x00 && ibuf[2] == 0x01 && ibuf[3] == 0x00 && ibuf[4] == 0xdb))) {
    /* 05 ... or 04 00 01 00 db -> Finger did not match any enrolled template */
    *outcome = SYNA_MATCH_NO_MATCH;
    goto finish_ok;
  }
  if (ilen < 1 || ibuf[0] != 3) {
    *outcome = SYNA_MATCH_RETRY;
    goto finish_ok;
  }

  /* Get match results: 60 00 00 00 00 */
  static const uint8_t res_cmd[5] = { 0x60, 0x00, 0x00, 0x00, 0x00 };
  if (!syna_tls_cmd(s->tls, res_cmd, sizeof(res_cmd), &rsp, &rsp_len, NULL, error))
    goto finish_cleanup;
  if (!syna_check_status(rsp, rsp_len, "match_results", error)) {
    g_free(rsp);
    goto finish_cleanup;
  }
  if (rsp_len < 4) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short match_results");
    goto finish_cleanup;
  }

  uint16_t dict_len = rd16(rsp + 2);
  if (4 + (size_t)dict_len > rsp_len) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated match_results");
    goto finish_cleanup;
  }

  const uint8_t *p = rsp + 4;
  size_t rem = dict_len;
  gboolean got_uid = FALSE, got_sub = FALSE;
  while (rem >= 4) {
    uint16_t k = rd16(p);
    uint16_t l = rd16(p + 2);
    p += 4; rem -= 4;
    if (l > rem) break;
    if (k == 1 && l >= 4 && usrid_out) {
      *usrid_out = rd32(p);
      got_uid = TRUE;
    } else if (k == 3 && l >= 2 && subtype_out) {
      *subtype_out = rd16(p);
      got_sub = TRUE;
    }
    p += l; rem -= l;
  }
  g_free(rsp);

  *outcome = (got_uid && got_sub) ? SYNA_MATCH_OK : SYNA_MATCH_NO_MATCH;

finish_ok:
  {
    uint8_t *crsp = NULL;
    size_t clen = 0;
    syna_tls_cmd(s->tls, cleanup_cmd, sizeof(cleanup_cmd), &crsp, &clen, NULL, NULL);
    g_free(crsp);
  }
  return TRUE;

finish_cleanup:
  {
    uint8_t *crsp = NULL;
    size_t clen = 0;
    syna_tls_cmd(s->tls, cleanup_cmd, sizeof(cleanup_cmd), &crsp, &clen, NULL, NULL);
    g_free(crsp);
  }
  return FALSE;
}

gboolean
syna_sensor_enroll_create(SynaTls *tls, GError **error)
{
  static const uint8_t cmd[5] = { 0x69, 0x01, 0x00, 0x00, 0x00 };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "create_enrollment", error);
  g_free(rsp);
  return ok;
}

gboolean
syna_sensor_enroll_end(SynaTls *tls, GError **error)
{
  static const uint8_t cmd[5] = { 0x69, 0x00, 0x00, 0x00, 0x00 };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "enrollment_update_end", error);
  g_free(rsp);
  return ok;
}

static gboolean
enrollment_update_once(SynaSensor *s, const uint8_t *prev, size_t prev_len,
                       uint8_t **rsp_out, size_t *rsp_len_out, GError **error)
{
  if (!syna_flash_write_enable(s->tls, s->blobs, error))
    return FALSE;

  uint8_t *cmd = g_malloc(1 + prev_len);
  cmd[0] = 0x6b;
  if (prev_len > 0)
    memcpy(cmd + 1, prev, prev_len);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_tls_cmd(s->tls, cmd, 1 + prev_len, &rsp, &rsp_len, NULL, error);
  g_free(cmd);
  if (ok)
    ok = syna_check_status(rsp, rsp_len, "enrollment_update", error);

  GError *c_err = NULL;
  if (!syna_flash_call_cleanups(s->tls, &c_err)) {
    if (ok) g_propagate_error(error, c_err);
    else g_clear_error(&c_err);
    ok = FALSE;
  }

  if (!ok) {
    g_free(rsp);
    return FALSE;
  }
  *rsp_out = rsp;
  *rsp_len_out = rsp_len;
  return TRUE;
}

gboolean
syna_sensor_enroll_step(SynaSensor *s, uint32_t *key_inout,
                        uint8_t **tmpl_inout, size_t *tmpl_len_inout,
                        uint8_t **tid_out, size_t *tid_len_out,
                        gboolean *stage_passed,
                        GCancellable *cancellable, GError **error)
{
  *stage_passed = FALSE;
  *tid_out = NULL;
  *tid_len_out = 0;

  GError *local_err = NULL;
  gboolean started = FALSE;
  uint32_t next_key = *key_inout;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  /* 0x68 <key u32> 00000000 */
  uint8_t cmd68[9] = { 0x68 };
  wr32(cmd68 + 1, *key_inout);
  wr32(cmd68 + 5, 0);

  if (!syna_tls_cmd(s->tls, cmd68, sizeof(cmd68), &rsp, &rsp_len, cancellable, &local_err))
    goto fail;
  if (!syna_check_status(rsp, rsp_len, "enrollment_update_start", &local_err)) {
    g_free(rsp);
    goto fail;
  }
  started = TRUE;
  if (rsp_len >= 6)
    next_key = rd32(rsp + 2);
  g_free(rsp);
  rsp = NULL;

  uint8_t ibuf[1024];
  size_t ilen = 0;
  if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, &local_err))
    goto fail;

  /* append_new_image: call 0x6b, wait_int, call 0x6b (keep key_inout/tmpl_inout untouched until verified) */
  if (!enrollment_update_once(s, *tmpl_inout, *tmpl_len_inout, &rsp, &rsp_len, &local_err))
    goto fail;
  g_free(rsp);
  rsp = NULL;

  if (!syna_usb_wait_int(s->tls->usb, ibuf, sizeof(ibuf), &ilen, cancellable, &local_err))
    goto fail;

  if (!enrollment_update_once(s, *tmpl_inout, *tmpl_len_inout, &rsp, &rsp_len, &local_err))
    goto fail;

  if (rsp_len < 4) {
    g_free(rsp);
    g_set_error(&local_err, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short append_new_image reply");
    goto fail;
  }

  uint16_t pay_len = rd16(rsp + 2);
  if (4 + (size_t)pay_len > rsp_len) {
    g_free(rsp);
    g_set_error(&local_err, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated append_new_image");
    goto fail;
  }

  const size_t magic_len = 0x38;
  const uint8_t *p = rsp + 4;
  size_t rem = pay_len;
  uint8_t *new_tmpl = NULL;
  size_t new_tmpl_len = 0;
  uint8_t *new_tid = NULL;
  size_t new_tid_len = 0;

  while (rem >= 4) {
    uint16_t tag = rd16(p);
    uint16_t l = rd16(p + 2);
    if (magic_len + l > rem)
      break;
    if (tag == 0) {
      g_free(new_tmpl);
      new_tmpl = g_memdup2(p, magic_len + l);
      new_tmpl_len = magic_len + l;
    } else if (tag == 3) {
      g_free(new_tid);
      new_tid = g_memdup2(p + magic_len, l);
      new_tid_len = l;
    }
    p += magic_len + l;
    rem -= magic_len + l;
  }
  g_free(rsp);

  /* Close this touch's update transaction unconditionally (mirrors python-validity finally: enrollment_update_end). */
  syna_sensor_enroll_end(s->tls, NULL);

  if (!new_tmpl && !new_tid) {
    fp_dbg("Enrollment update returned no usable sample; discarding touch");
    return TRUE;
  }

  *key_inout = next_key;
  if (new_tmpl) {
    g_free(*tmpl_inout);
    *tmpl_inout = new_tmpl;
    *tmpl_len_inout = new_tmpl_len;
  }
  if (new_tid) {
    *tid_out = new_tid;
    *tid_len_out = new_tid_len;
  }

  *stage_passed = TRUE;
  return TRUE;

fail:
  if (started)
    syna_sensor_enroll_end(s->tls, NULL);

  /* If not cancelled and not a USB transport/disconnect error, discard this wrong sample cleanly and retry. */
  if (local_err &&
      !(cancellable && g_cancellable_is_cancelled(cancellable)) &&
      !g_error_matches(local_err, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      local_err->domain != G_USB_DEVICE_ERROR) {
    fp_warn("Enrollment rejected one sensor sample (%s); asking for another touch",
            local_err->message);
    g_clear_error(&local_err);
    syna_usb_drain_int(s->tls->usb, 30);
    *stage_passed = FALSE;
    return TRUE;
  }

  if (local_err)
    g_propagate_error(error, local_err);
  return FALSE;
}
