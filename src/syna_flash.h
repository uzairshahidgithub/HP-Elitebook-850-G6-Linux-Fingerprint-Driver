#pragma once

#include "syna_tls.h"
#include "syna_tables.h"
#include <fprint.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
  uint8_t  id;
  uint8_t  type;
  uint16_t access_lvl;
  uint32_t offset;
  uint32_t size;
} SynaPartitionInfo;

typedef struct {
  const SynaFlashIcInfo *ic;
  uint16_t blocks;
  uint16_t blocksize;
  SynaPartitionInfo *partitions;
  size_t num_partitions;
} SynaFlashInfo;

typedef struct {
  uint16_t major;
  uint16_t minor;
  uint32_t buildtime;
  uint16_t num_modules;
} SynaFwInfo;

typedef struct {
  uint16_t dbid;
  uint16_t subtype;
  uint16_t storage;
  uint16_t val_size;
} SynaDbFinger;

typedef struct {
  uint16_t dbid;
  uint8_t  sid_bytes[0x4c];
  size_t   sid_len;
  GArray  *fingers; /* SynaDbFinger */
} SynaDbUser;

typedef struct {
  uint32_t total;
  uint32_t used;
  uint32_t free;
  uint16_t records;     /* Total DB objects, including deleted records */
  uint16_t root_count;  /* Number of root object IDs following this header */
  uint16_t root_id;     /* First root ID; cleanup requires exactly one root */
} SynaDbInfo;

void syna_flash_info_free(SynaFlashInfo *info);
gboolean syna_flash_get_info(SynaTls *tls, SynaFlashInfo *out, GError **error);
gboolean syna_flash_get_fw_info(SynaTls *tls, uint8_t partition, SynaFwInfo *out,
                                gboolean *found, GError **error);
gboolean syna_flash_read(SynaTls *tls, uint8_t partition, uint32_t addr, uint32_t size,
                         uint8_t **out_buf, size_t *out_len, GError **error);
gboolean syna_flash_read_all(SynaTls *tls, uint8_t partition, uint32_t start, uint32_t size,
                             uint8_t **out_buf, size_t *out_len, GError **error);
gboolean syna_flash_erase(SynaTls *tls, const SynaPidBlobs *blobs, uint8_t partition, GError **error);
gboolean syna_flash_write_all(SynaTls *tls, const SynaPidBlobs *blobs, uint8_t partition,
                              uint32_t ptr, const uint8_t *buf, size_t len, GError **error);

gboolean syna_flash_call_cleanups(SynaTls *tls, GError **error);
gboolean syna_flash_write_enable(SynaTls *tls, const SynaPidBlobs *blobs, GError **error);

/* StgWindsor Biometric DB operations */
uint16_t syna_fp_finger_to_subtype(FpFinger finger);
FpFinger syna_subtype_to_fp_finger(uint16_t subtype);

void syna_make_uid_sid_bytes(uint32_t uid, uint8_t out_buf[0x4c], size_t *out_len);
uint32_t syna_extract_uid_from_sid_bytes(const uint8_t *buf, size_t len);
void syna_db_user_free(SynaDbUser *usr);

gboolean syna_db_get_info(SynaTls *tls, SynaDbInfo *out, GError **error);
/* Rebuild the template database only after proving it has no live templates. */
gboolean syna_db_reclaim_deleted_if_empty(SynaTls *tls, const SynaPidBlobs *blobs,
                                          gboolean *reclaimed, gboolean *modified,
                                          GError **error);
gboolean syna_db_get_user_storage(SynaTls *tls, const char *name, uint16_t *dbid_out,
                                  GArray **user_ids_out, GError **error);
gboolean syna_db_lookup_user(SynaTls *tls, uint16_t stg_dbid, uint32_t uid,
                             SynaDbUser **usr_out, GError **error);
gboolean syna_db_get_user(SynaTls *tls, uint16_t user_dbid,
                          SynaDbUser **usr_out, GError **error);
gboolean syna_db_new_user(SynaTls *tls, const SynaPidBlobs *blobs, uint16_t stg_dbid,
                          uint32_t uid, uint16_t *user_dbid_out, GError **error);
gboolean syna_db_new_finger(SynaTls *tls, const SynaPidBlobs *blobs, uint16_t stg_dbid,
                            uint16_t user_dbid, uint16_t subtype,
                            const uint8_t *tmpl, size_t tmpl_len,
                            const uint8_t *tid, size_t tid_len,
                            uint16_t *recid_out, GError **error);
gboolean syna_db_del_record(SynaTls *tls, const SynaPidBlobs *blobs,
                            uint16_t dbid, GError **error);
