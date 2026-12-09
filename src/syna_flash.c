#define FP_COMPONENT "synaptics-hp-tod"

#include "syna_flash.h"
#include <fpi-log.h>
#include <fpi-device.h>
#include <string.h>

#define SYNA_DB_ENROLLMENT_RESERVE (32u * 1024u)

typedef struct {
  uint16_t dbid;
  uint16_t type;
} SynaDbNodeRef;

static inline uint16_t
rd_u16_le(const uint8_t *p)
{
  return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t
rd_u32_le(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void
wr_u16_le(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v & 0xff);
  p[1] = (uint8_t)(v >> 8);
}

static inline void
wr_u32_le(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xff);
  p[1] = (uint8_t)((v >> 8) & 0xff);
  p[2] = (uint8_t)((v >> 16) & 0xff);
  p[3] = (uint8_t)((v >> 24) & 0xff);
}

void
syna_flash_info_free(SynaFlashInfo *info)
{
  if (!info) return;
  g_clear_pointer(&info->partitions, g_free);
  info->num_partitions = 0;
}

gboolean
syna_flash_get_info(SynaTls *tls, SynaFlashInfo *out, GError **error)
{
  uint8_t cmd = 0x3e;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  memset(out, 0, sizeof(*out));
  if (!syna_tls_cmd(tls, &cmd, 1, &rsp, &rsp_len, NULL, error))
    return FALSE;

  if (!syna_check_status(rsp, rsp_len, "get_flash_info", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 2 + 14) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short flash info reply");
    return FALSE;
  }

  const uint8_t *hdr = rsp + 2;
  uint16_t jid0 = rd_u16_le(hdr + 0);
  uint16_t jid1 = rd_u16_le(hdr + 2);
  uint16_t blocks = rd_u16_le(hdr + 4);
  uint16_t blocksize = rd_u16_le(hdr + 8);
  uint16_t pcnt = rd_u16_le(hdr + 12);

  if (rsp_len < (size_t)(2 + 14 + pcnt * 12)) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated flash partition table");
    return FALSE;
  }

  out->ic = syna_lookup_flash_ic(jid0, jid1, (uint32_t)blocks * (uint32_t)blocksize);
  out->blocks = blocks;
  out->blocksize = blocksize;
  out->num_partitions = pcnt;
  if (pcnt > 0) {
    out->partitions = g_new0(SynaPartitionInfo, pcnt);
    const uint8_t *p = rsp + 2 + 14;
    for (size_t i = 0; i < pcnt; i++, p += 12) {
      out->partitions[i].id = p[0];
      out->partitions[i].type = p[1];
      out->partitions[i].access_lvl = rd_u16_le(p + 2);
      out->partitions[i].offset = rd_u32_le(p + 4);
      out->partitions[i].size = rd_u32_le(p + 8);
    }
  }

  g_free(rsp);
  return TRUE;
}

gboolean
syna_flash_get_fw_info(SynaTls *tls, uint8_t partition, SynaFwInfo *out,
                       gboolean *found, GError **error)
{
  uint8_t cmd[2] = { 0x43, partition };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (found) *found = FALSE;
  if (out) memset(out, 0, sizeof(*out));

  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;

  uint16_t st = syna_rsp_status(rsp, rsp_len);
  if (st == 0x04b0) {
    g_free(rsp);
    return TRUE; /* No fwext in this partition */
  }
  if (!syna_check_status(rsp, rsp_len, "get_fw_info", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len >= 12 && out) {
    out->major = rd_u16_le(rsp + 2);
    out->minor = rd_u16_le(rsp + 4);
    out->num_modules = rd_u16_le(rsp + 6);
    out->buildtime = rd_u32_le(rsp + 8);
  }
  if (found) *found = TRUE;
  g_free(rsp);
  return TRUE;
}

gboolean
syna_flash_call_cleanups(SynaTls *tls, GError **error)
{
  /* 0x1a commits pending DB mutations. It is not flash compaction: DB info
   * continues counting deleted objects, so do not assume a delete reclaimed
   * capacity just because this command succeeded. */
  uint8_t cmd = 0x1a;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (!syna_tls_cmd(tls, &cmd, 1, &rsp, &rsp_len, NULL, error))
    return FALSE;

  uint16_t st = syna_rsp_status(rsp, rsp_len);
  if (st == 0 || st == 0x0491) {
    g_free(rsp);
    return TRUE;
  }
  gboolean ok = syna_check_status(rsp, rsp_len, "call_cleanups", error);
  g_free(rsp);
  return ok;
}

gboolean
syna_flash_write_enable(SynaTls *tls, const SynaPidBlobs *blobs, GError **error)
{
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!blobs || !blobs->db_write_enable) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_SUPPORTED, "No db_write_enable blob");
    return FALSE;
  }
  if (!syna_tls_cmd(tls, blobs->db_write_enable, blobs->db_write_enable_len, &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "db_write_enable", error);
  g_free(rsp);
  return ok;
}

gboolean
syna_flash_read(SynaTls *tls, uint8_t partition, uint32_t addr, uint32_t size,
                uint8_t **out_buf, size_t *out_len, GError **error)
{
  uint8_t cmd[13] = { 0x40, partition, 1, 0, 0 };
  wr_u32_le(cmd + 5, addr);
  wr_u32_le(cmd + 9, size);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "read_flash", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 8) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short read_flash reply");
    return FALSE;
  }
  uint32_t sz = rd_u32_le(rsp + 2);
  if (8 + (size_t)sz > rsp_len) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated read_flash payload");
    return FALSE;
  }
  *out_buf = g_memdup2(rsp + 8, sz);
  *out_len = sz;
  g_free(rsp);
  return TRUE;
}

gboolean
syna_flash_read_all(SynaTls *tls, uint8_t partition, uint32_t start, uint32_t size,
                    uint8_t **out_buf, size_t *out_len, GError **error)
{
  const uint32_t bs = 0x1000;
  GByteArray *arr = g_byte_array_sized_new(size);
  for (uint32_t off = 0; off < size; off += bs) {
    uint8_t *blk = NULL;
    size_t blk_len = 0;
    if (!syna_flash_read(tls, partition, start + off, bs, &blk, &blk_len, error)) {
      g_byte_array_free(arr, TRUE);
      return FALSE;
    }
    g_byte_array_append(arr, blk, (guint)blk_len);
    g_free(blk);
  }
  if (arr->len > size)
    g_byte_array_set_size(arr, size);
  *out_len = arr->len;
  *out_buf = g_byte_array_free(arr, FALSE);
  return TRUE;
}

gboolean
syna_flash_erase(SynaTls *tls, const SynaPidBlobs *blobs, uint8_t partition, GError **error)
{
  if (!syna_flash_write_enable(tls, blobs, error))
    return FALSE;

  uint8_t cmd[2] = { 0x3f, partition };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error);
  if (ok) {
    ok = syna_check_status(rsp, rsp_len, "erase_flash", error);
    g_free(rsp);
  }
  GError *c_err = NULL;
  if (!syna_flash_call_cleanups(tls, &c_err)) {
    if (ok) g_propagate_error(error, c_err);
    else g_clear_error(&c_err);
    ok = FALSE;
  }
  return ok;
}

gboolean
syna_flash_write_all(SynaTls *tls, const SynaPidBlobs *blobs, uint8_t partition,
                     uint32_t ptr, const uint8_t *buf, size_t len, GError **error)
{
  const size_t bs = 0x1000;
  size_t off = 0;

  while (off < len) {
    size_t chunk = MIN(bs, len - off);
    if (!syna_flash_write_enable(tls, blobs, error))
      return FALSE;

    uint8_t *cmd = g_malloc(13 + chunk);
    cmd[0] = 0x41;
    cmd[1] = partition;
    cmd[2] = 1;
    cmd[3] = 0;
    cmd[4] = 0;
    wr_u32_le(cmd + 5, ptr + (uint32_t)off);
    wr_u32_le(cmd + 9, (uint32_t)chunk);
    memcpy(cmd + 13, buf + off, chunk);

    uint8_t *rsp = NULL;
    size_t rsp_len = 0;
    gboolean ok = syna_tls_cmd(tls, cmd, 13 + chunk, &rsp, &rsp_len, NULL, error);
    g_free(cmd);
    if (ok) {
      ok = syna_check_status(rsp, rsp_len, "write_flash", error);
      g_free(rsp);
    }
    GError *c_err = NULL;
    if (!syna_flash_call_cleanups(tls, &c_err)) {
      if (ok) g_propagate_error(error, c_err);
      else g_clear_error(&c_err);
      ok = FALSE;
    }
    if (!ok)
      return FALSE;

    off += chunk;
  }
  return TRUE;
}

/* Validity / ANSI381 finger subtype mapping */
uint16_t
syna_fp_finger_to_subtype(FpFinger finger)
{
  switch (finger) {
    case FP_FINGER_RIGHT_THUMB:  return 1;
    case FP_FINGER_RIGHT_INDEX:  return 2;
    case FP_FINGER_RIGHT_MIDDLE: return 3;
    case FP_FINGER_RIGHT_RING:   return 4;
    case FP_FINGER_RIGHT_LITTLE: return 5;
    case FP_FINGER_LEFT_THUMB:   return 6;
    case FP_FINGER_LEFT_INDEX:   return 7;
    case FP_FINGER_LEFT_MIDDLE:  return 8;
    case FP_FINGER_LEFT_RING:    return 9;
    case FP_FINGER_LEFT_LITTLE:  return 10;
    default:                     return 0xf5;
  }
}

FpFinger
syna_subtype_to_fp_finger(uint16_t subtype)
{
  switch (subtype) {
    case 1:    return FP_FINGER_RIGHT_THUMB;
    case 2:    return FP_FINGER_RIGHT_INDEX;
    case 3:    return FP_FINGER_RIGHT_MIDDLE;
    case 4:    return FP_FINGER_RIGHT_RING;
    case 5:    return FP_FINGER_RIGHT_LITTLE;
    case 6:    return FP_FINGER_LEFT_THUMB;
    case 7:    return FP_FINGER_LEFT_INDEX;
    case 8:    return FP_FINGER_LEFT_MIDDLE;
    case 9:    return FP_FINGER_LEFT_RING;
    case 10:   return FP_FINGER_LEFT_LITTLE;
    case 0xf5: return FP_FINGER_RIGHT_THUMB;
    case 0xf6: return FP_FINGER_RIGHT_INDEX;
    case 0xf7: return FP_FINGER_RIGHT_MIDDLE;
    case 0xf8: return FP_FINGER_RIGHT_RING;
    case 0xf9: return FP_FINGER_RIGHT_LITTLE;
    case 0xfa: return FP_FINGER_LEFT_THUMB;
    case 0xfb: return FP_FINGER_LEFT_INDEX;
    case 0xfc: return FP_FINGER_LEFT_MIDDLE;
    case 0xfd: return FP_FINGER_LEFT_RING;
    case 0xfe: return FP_FINGER_LEFT_LITTLE;
    default:   return FP_FINGER_UNKNOWN;
  }
}

void
syna_make_uid_sid_bytes(uint32_t uid, uint8_t out_buf[0x4c], size_t *out_len)
{
  /* Matches python-validity identity_to_bytes: type=3, len=28, S-1-5-21-111111111-1111111111-1111111111-<uid>, zero-padded to 0x4c */
  memset(out_buf, 0, 0x4c);
  wr_u32_le(out_buf + 0, 3);
  wr_u32_le(out_buf + 4, 28);
  uint8_t *sid = out_buf + 8;
  sid[0] = 1; /* revision */
  sid[1] = 5; /* subauthority count */
  /* 6-byte big-endian authority = 5 */
  sid[7] = 5;
  wr_u32_le(sid + 8,  21);
  wr_u32_le(sid + 12, 111111111U);
  wr_u32_le(sid + 16, 1111111111U);
  wr_u32_le(sid + 20, 1111111111U);
  wr_u32_le(sid + 24, uid);
  *out_len = 0x4c;
}

uint32_t
syna_extract_uid_from_sid_bytes(const uint8_t *buf, size_t len)
{
  if (!buf || len < 12)
    return 0;

  /* StgWindsor identity wrapper: u32 type (3), u32 inner_len (e.g. 28), then SID bytes */
  uint32_t id_type = rd_u32_le(buf + 0);
  uint32_t inner_len = rd_u32_le(buf + 4);
  if (id_type == 3 && inner_len >= 12 && (size_t)8 + inner_len <= len)
    return rd_u32_le(buf + 8 + inner_len - 4);

  /* Raw Windows binary SID fallback: rev=1, subauth_cnt at [1] */
  if (buf[0] == 1 && buf[1] >= 1) {
    size_t sid_sz = 8 + 4 * (size_t)buf[1];
    if (sid_sz <= len)
      return rd_u32_le(buf + sid_sz - 4);
  }
  return 0;
}

void
syna_db_user_free(SynaDbUser *usr)
{
  if (!usr) return;
  if (usr->fingers)
    g_array_free(usr->fingers, TRUE);
  g_free(usr);
}

gboolean
syna_db_get_info(SynaTls *tls, SynaDbInfo *out, GError **error)
{
  uint8_t cmd = 0x45;
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (!syna_tls_cmd(tls, &cmd, 1, &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "db_info", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 2 + 24) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short db_info");
    return FALSE;
  }
  const uint8_t *p = rsp + 2;
  out->total = rd_u32_le(p + 8);
  out->used = rd_u32_le(p + 12);
  out->free = rd_u32_le(p + 16);
  /* These are separate uint16 fields. Reading them as one uint32 combined
   * total_objects with nroots, yielding bogus counts such as 65558. */
  out->records = rd_u16_le(p + 20);
  out->root_count = rd_u16_le(p + 22);
  if ((size_t)rsp_len < 2 + 24 + (size_t)out->root_count * 2) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                "Truncated db_info root list (roots=%u)", out->root_count);
    return FALSE;
  }
  out->root_id = out->root_count ? rd_u16_le(p + 24) : 0;
  g_free(rsp);
  return TRUE;
}

static gboolean
syna_db_get_children(SynaTls *tls, uint16_t dbid, uint16_t *type_out,
                     GArray **children_out, GError **error)
{
  uint8_t cmd[3] = { 0x46, 0, 0 };
  wr_u16_le(cmd + 1, dbid);
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  *children_out = NULL;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "db_get_children", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 14) {
    g_free(rsp);
    g_set_error_literal(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                        "Short database children reply");
    return FALSE;
  }

  uint16_t child_count = rd_u16_le(rsp + 10);
  if ((size_t)rsp_len < 14 + (size_t)child_count * 4) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                "Truncated database children reply (children=%u)", child_count);
    return FALSE;
  }

  if (type_out)
    *type_out = rd_u16_le(rsp + 4);
  GArray *children = g_array_sized_new(FALSE, FALSE, sizeof(SynaDbNodeRef), child_count);
  for (uint16_t i = 0; i < child_count; i++) {
    const uint8_t *entry = rsp + 14 + (size_t)i * 4;
    SynaDbNodeRef child = { rd_u16_le(entry), rd_u16_le(entry + 2) };
    g_array_append_val(children, child);
  }
  g_free(rsp);
  *children_out = children;
  return TRUE;
}

static gboolean
syna_db_record_type_is_known(uint16_t type)
{
  /* Types used by the StgWindsor DB API: storage, user, finger, and data.
   * Type 1 is the firmware's top-level container used when creating storage. */
  return type == 1 || type == 4 || type == 5 || type == 6 ||
         type == 8 || type == 0x0b;
}

static gboolean
syna_db_tree_is_empty_and_known(SynaTls *tls, const SynaDbInfo *info,
                                gboolean *has_templates, gboolean *known,
                                GError **error)
{
  *has_templates = FALSE;
  *known = FALSE;
  if (info->root_count != 1 || info->root_id == 0) {
    fp_warn("Skipping sensor database cleanup: expected one non-zero root, found %u (id=%u)",
            info->root_count, info->root_id);
    return TRUE;
  }

  GArray *queue = g_array_new(FALSE, FALSE, sizeof(SynaDbNodeRef));
  GHashTable *visited = g_hash_table_new(g_direct_hash, g_direct_equal);
  SynaDbNodeRef root = { info->root_id, 0 };
  g_array_append_val(queue, root);
  for (guint index = 0; index < queue->len; index++) {
    SynaDbNodeRef current = g_array_index(queue, SynaDbNodeRef, index);
    gpointer key = GUINT_TO_POINTER((guint)current.dbid + 1);
    if (g_hash_table_contains(visited, key))
      continue;
    g_hash_table_add(visited, key);
    if (g_hash_table_size(visited) > info->records) {
      fp_warn("Skipping sensor database cleanup: live tree exceeds reported object count");
      goto done;
    }

    uint16_t parent_type = 0;
    GArray *children = NULL;
    if (!syna_db_get_children(tls, current.dbid, &parent_type, &children, error)) {
      g_hash_table_unref(visited);
      g_array_unref(queue);
      return FALSE;
    }
    if (!syna_db_record_type_is_known(parent_type)) {
      fp_warn("Skipping sensor database cleanup: unrecognized live record type 0x%04x", parent_type);
      g_array_unref(children);
      goto done;
    }
    if (parent_type == 6 || parent_type == 0x0b) {
      *has_templates = TRUE;
      g_array_unref(children);
      goto done;
    }

    for (guint i = 0; i < children->len; i++) {
      SynaDbNodeRef child = g_array_index(children, SynaDbNodeRef, i);
      if (!syna_db_record_type_is_known(child.type)) {
        fp_warn("Skipping sensor database cleanup: unrecognized live child type 0x%04x", child.type);
        g_array_unref(children);
        goto done;
      }
      if (child.type == 6 || child.type == 0x0b) {
        *has_templates = TRUE;
        g_array_unref(children);
        goto done;
      }
      g_array_append_val(queue, child);
    }
    g_array_unref(children);
  }
  *known = TRUE;

done:
  g_hash_table_unref(visited);
  g_array_unref(queue);
  return TRUE;
}

gboolean
syna_db_get_user_storage(SynaTls *tls, const char *name, uint16_t *dbid_out,
                         GArray **user_ids_out, GError **error)
{
  size_t nlen = name && name[0] ? strlen(name) + 1 : 0;
  uint8_t *cmd = g_malloc(5 + nlen);
  cmd[0] = 0x4b;
  wr_u16_le(cmd + 1, 0);
  wr_u16_le(cmd + 3, (uint16_t)nlen);
  if (nlen > 0)
    memcpy(cmd + 5, name, nlen);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_tls_cmd(tls, cmd, 5 + nlen, &rsp, &rsp_len, NULL, error);
  g_free(cmd);
  if (!ok)
    return FALSE;

  uint16_t st = syna_rsp_status(rsp, rsp_len);
  if (st == 0x04b3) {
    g_free(rsp);
    *dbid_out = 0;
    if (user_ids_out) *user_ids_out = NULL;
    return TRUE;
  }
  if (!syna_check_status(rsp, rsp_len, "get_user_storage", error)) {
    g_free(rsp);
    return FALSE;
  }
  if (rsp_len < 10) {
    g_free(rsp);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short user_storage");
    return FALSE;
  }

  uint16_t recid = rd_u16_le(rsp + 2);
  uint16_t usercnt = rd_u16_le(rsp + 4);
  if (dbid_out) *dbid_out = recid;
  if (user_ids_out) {
    GArray *arr = g_array_new(FALSE, FALSE, sizeof(uint16_t));
    for (uint16_t i = 0; i < usercnt && (size_t)(10 + i * 4 + 4) <= rsp_len; i++) {
      uint16_t uid = rd_u16_le(rsp + 10 + i * 4);
      g_array_append_val(arr, uid);
    }
    *user_ids_out = arr;
  }
  g_free(rsp);
  return TRUE;
}

static SynaDbUser *
parse_db_user_rsp(const uint8_t *rsp, size_t rsp_len, GError **error)
{
  if (rsp_len < 10) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Short user reply");
    return NULL;
  }
  uint16_t recid = rd_u16_le(rsp + 2);
  uint16_t fingercnt = rd_u16_le(rsp + 4);
  uint16_t id_sz = rd_u16_le(rsp + 8);
  if ((size_t)(10 + fingercnt * 8 + id_sz) > rsp_len) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated user reply");
    return NULL;
  }
  SynaDbUser *usr = g_new0(SynaDbUser, 1);
  usr->dbid = recid;
  usr->fingers = g_array_new(FALSE, FALSE, sizeof(SynaDbFinger));
  const uint8_t *ftab = rsp + 10;
  for (uint16_t i = 0; i < fingercnt; i++) {
    SynaDbFinger f;
    f.dbid = rd_u16_le(ftab + i * 8 + 0);
    f.subtype = rd_u16_le(ftab + i * 8 + 2);
    f.storage = rd_u16_le(ftab + i * 8 + 4);
    f.val_size = rd_u16_le(ftab + i * 8 + 6);
    g_array_append_val(usr->fingers, f);
  }
  const uint8_t *id_ptr = ftab + fingercnt * 8;
  size_t copy_len = MIN((size_t)id_sz, sizeof(usr->sid_bytes));
  memcpy(usr->sid_bytes, id_ptr, copy_len);
  usr->sid_len = copy_len;
  return usr;
}

gboolean
syna_db_lookup_user(SynaTls *tls, uint16_t stg_dbid, uint32_t uid,
                    SynaDbUser **usr_out, GError **error)
{
  uint8_t id_buf[0x4c];
  size_t id_len = 0;
  syna_make_uid_sid_bytes(uid, id_buf, &id_len);

  uint8_t cmd[7 + 0x4c];
  cmd[0] = 0x4a;
  wr_u16_le(cmd + 1, 0);
  wr_u16_le(cmd + 3, stg_dbid);
  wr_u16_le(cmd + 5, (uint16_t)id_len);
  memcpy(cmd + 7, id_buf, id_len);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, 7 + id_len, &rsp, &rsp_len, NULL, error))
    return FALSE;

  uint16_t st = syna_rsp_status(rsp, rsp_len);
  if (st == 0x04b3) {
    g_free(rsp);
    *usr_out = NULL;
    return TRUE;
  }
  if (!syna_check_status(rsp, rsp_len, "lookup_user", error)) {
    g_free(rsp);
    return FALSE;
  }
  *usr_out = parse_db_user_rsp(rsp, rsp_len, error);
  g_free(rsp);
  return *usr_out != NULL;
}

gboolean
syna_db_get_user(SynaTls *tls, uint16_t user_dbid,
                 SynaDbUser **usr_out, GError **error)
{
  uint8_t cmd[7] = { 0x4a, 0, 0, 0, 0, 0, 0 };
  wr_u16_le(cmd + 1, user_dbid);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  if (!syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error))
    return FALSE;
  if (!syna_check_status(rsp, rsp_len, "get_user", error)) {
    g_free(rsp);
    return FALSE;
  }
  *usr_out = parse_db_user_rsp(rsp, rsp_len, error);
  g_free(rsp);
  return *usr_out != NULL;
}

static gboolean
db_new_record(SynaTls *tls, const SynaPidBlobs *blobs,
              uint16_t parent, uint16_t typ, uint16_t storage,
              const uint8_t *data, size_t data_len,
              uint16_t *recid_out, GError **error)
{
  SynaDbInfo info;
  if (!syna_db_get_info(tls, &info, error))
    return FALSE;

  if (info.free < data_len + 64) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_FULL,
                "Sensor shared fingerprint database full (free=%u of %u bytes, need=%zu; total DB objects including deleted=%u, root entries=%u)",
                info.free, info.total, data_len + 64, info.records, info.root_count);
    return FALSE;
  }

  if (!syna_flash_write_enable(tls, blobs, error))
    return FALSE;

  uint8_t *cmd = g_malloc(9 + data_len);
  cmd[0] = 0x47;
  wr_u16_le(cmd + 1, parent);
  wr_u16_le(cmd + 3, typ);
  wr_u16_le(cmd + 5, storage);
  wr_u16_le(cmd + 7, (uint16_t)data_len);
  if (data_len > 0)
    memcpy(cmd + 9, data, data_len);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_tls_cmd(tls, cmd, 9 + data_len, &rsp, &rsp_len, NULL, error);
  g_free(cmd);
  if (ok) {
    ok = syna_check_status(rsp, rsp_len, "new_record", error);
    if (ok && rsp_len >= 4 && recid_out)
      *recid_out = rd_u16_le(rsp + 2);
    g_free(rsp);
  }

  GError *c_err = NULL;
  if (!syna_flash_call_cleanups(tls, &c_err)) {
    if (ok) g_propagate_error(error, c_err);
    else g_clear_error(&c_err);
    ok = FALSE;
  }
  return ok;
}

gboolean
syna_db_reclaim_deleted_if_empty(SynaTls *tls, const SynaPidBlobs *blobs,
                                 gboolean *reclaimed, gboolean *modified,
                                 GError **error)
{
  if (reclaimed) *reclaimed = FALSE;
  if (modified) *modified = FALSE;

  SynaDbInfo info;
  if (!syna_db_get_info(tls, &info, error))
    return FALSE;
  if (info.free >= SYNA_DB_ENROLLMENT_RESERVE)
    return TRUE;

  gboolean has_templates = FALSE;
  gboolean known_tree = FALSE;
  if (!syna_db_tree_is_empty_and_known(tls, &info, &has_templates, &known_tree, error))
    return FALSE;
  if (has_templates) {
    fp_warn("Skipping automatic sensor database cleanup: active fingerprint template exists; preserving enrolled prints");
    return TRUE;
  }
  if (!known_tree) {
    fp_warn("Skipping automatic sensor database cleanup: the complete live record tree could not be proven safe to reset");
    return TRUE;
  }

  uint16_t storage_id = 0;
  GArray *user_ids = NULL;
  if (!syna_db_get_user_storage(tls, "StgWindsor", &storage_id, &user_ids, error))
    return FALSE;
  if (storage_id == 0) {
    if (user_ids) g_array_unref(user_ids);
    fp_warn("Skipping automatic sensor database cleanup: StgWindsor storage is missing");
    return TRUE;
  }

  for (guint i = 0; user_ids && i < user_ids->len; i++) {
    uint16_t user_id = g_array_index(user_ids, uint16_t, i);
    SynaDbUser *user = NULL;
    if (!syna_db_get_user(tls, user_id, &user, error)) {
      if (user_ids) g_array_unref(user_ids);
      return FALSE;
    }
    gboolean has_fingers = user && user->fingers && user->fingers->len > 0;
    syna_db_user_free(user);
    if (has_fingers) {
      if (user_ids) g_array_unref(user_ids);
      fp_warn("Skipping automatic sensor database cleanup: fprintd still lists enrolled templates");
      return TRUE;
    }
  }
  if (user_ids) g_array_unref(user_ids);

  SynaFlashInfo flash = { 0 };
  if (!syna_flash_get_info(tls, &flash, error))
    return FALSE;
  uint8_t db_partition = 0;
  guint db_partitions = 0;
  for (size_t i = 0; i < flash.num_partitions; i++) {
    if (flash.partitions[i].type == 3 && flash.partitions[i].size >= info.total) {
      db_partition = flash.partitions[i].id;
      db_partitions++;
    }
  }
  syna_flash_info_free(&flash);
  if (db_partitions != 1) {
    fp_warn("Skipping automatic sensor database cleanup: found %u unambiguous template database partitions", db_partitions);
    return TRUE;
  }

  fp_warn("Reclaiming deleted sensor database history: no live templates found; erasing only the template database partition %u", db_partition);
  if (modified) *modified = TRUE;
  if (!syna_flash_erase(tls, blobs, db_partition, error))
    return FALSE;

  static const uint8_t storage_name[] = "StgWindsor";
  uint16_t new_storage_id = 0;
  if (!db_new_record(tls, blobs, 1, 4, 3, storage_name,
                     sizeof(storage_name), &new_storage_id, error))
    return FALSE;

  uint16_t verify_storage_id = 0;
  GArray *verify_users = NULL;
  if (!syna_db_get_user_storage(tls, "StgWindsor", &verify_storage_id,
                                &verify_users, error))
    return FALSE;
  gboolean verified = verify_storage_id == new_storage_id &&
                      (!verify_users || verify_users->len == 0);
  if (verify_users) g_array_unref(verify_users);
  if (!verified) {
    g_set_error_literal(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                        "The empty sensor database was rebuilt but StgWindsor verification failed");
    return FALSE;
  }

  SynaDbInfo after;
  if (!syna_db_get_info(tls, &after, error))
    return FALSE;
  if (after.free < SYNA_DB_ENROLLMENT_RESERVE) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_FULL,
                "Sensor database reset completed but only %u bytes are free", after.free);
    return FALSE;
  }

  fp_warn("Sensor database history reclaimed and empty StgWindsor storage verified (free=%u of %u bytes)",
          after.free, after.total);
  if (reclaimed) *reclaimed = TRUE;
  return TRUE;
}

gboolean
syna_db_new_user(SynaTls *tls, const SynaPidBlobs *blobs, uint16_t stg_dbid,
                 uint32_t uid, uint16_t *user_dbid_out, GError **error)
{
  uint8_t id_buf[0x4c];
  size_t id_len = 0;
  syna_make_uid_sid_bytes(uid, id_buf, &id_len);
  return db_new_record(tls, blobs, stg_dbid, 5, stg_dbid, id_buf, id_len, user_dbid_out, error);
}

gboolean
syna_db_new_finger(SynaTls *tls, const SynaPidBlobs *blobs, uint16_t stg_dbid,
                   uint16_t user_dbid, uint16_t subtype,
                   const uint8_t *tmpl, size_t tmpl_len,
                   const uint8_t *tid, size_t tid_len,
                   uint16_t *recid_out, GError **error)
{
  size_t inner_len = 4 + tmpl_len + 4 + tid_len;
  size_t total_len = 8 + inner_len + 0x20;
  uint8_t *tinfo = g_malloc0(total_len);

  wr_u16_le(tinfo + 0, subtype);
  wr_u16_le(tinfo + 2, 3);
  wr_u16_le(tinfo + 4, (uint16_t)inner_len);
  wr_u16_le(tinfo + 6, 0x20);

  uint8_t *p = tinfo + 8;
  wr_u16_le(p + 0, 1);
  wr_u16_le(p + 2, (uint16_t)tmpl_len);
  memcpy(p + 4, tmpl, tmpl_len);
  p += 4 + tmpl_len;

  wr_u16_le(p + 0, 2);
  wr_u16_le(p + 2, (uint16_t)tid_len);
  memcpy(p + 4, tid, tid_len);

  gboolean ok = db_new_record(tls, blobs, user_dbid, 0x0b, stg_dbid,
                              tinfo, total_len, recid_out, error);
  g_free(tinfo);
  return ok;
}

gboolean
syna_db_del_record(SynaTls *tls, const SynaPidBlobs *blobs,
                   uint16_t dbid, GError **error)
{
  if (!syna_flash_write_enable(tls, blobs, error))
    return FALSE;

  uint8_t cmd[3];
  cmd[0] = 0x48;
  wr_u16_le(cmd + 1, dbid);

  uint8_t *rsp = NULL;
  size_t rsp_len = 0;
  gboolean ok = syna_tls_cmd(tls, cmd, sizeof(cmd), &rsp, &rsp_len, NULL, error);
  if (ok) {
    ok = syna_check_status(rsp, rsp_len, "del_record", error);
    g_free(rsp);
  }

  GError *c_err = NULL;
  if (!syna_flash_call_cleanups(tls, &c_err)) {
    if (ok) g_propagate_error(error, c_err);
    else g_clear_error(&c_err);
    ok = FALSE;
  }
  return ok;
}
