#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint16_t sensor_type;
  uint16_t bytes_per_line;
  uint16_t repeat_multiplier;
  uint16_t lines_per_calibration_data;
  uint16_t line_width;
  const uint8_t *calibration_blob;
  size_t calibration_blob_len;
} SynaSensorTypeInfo;

typedef struct {
  uint16_t major;
  uint16_t minor;
  uint16_t build;
  uint16_t u1;
  uint16_t dev_type;
  uint16_t a0;
  uint16_t a1;
  const uint8_t *blob;
  size_t blob_len;
} SynaSensorCaptureProg;

typedef struct {
  uint16_t major;
  uint16_t type;
  uint8_t version;
  uint8_t version_mask;
  const char *name;
} SynaDeviceInfo;

typedef struct {
  const char *name;
  uint32_t size;
  uint16_t jid0;
  uint16_t jid1;
  uint32_t sector_size;
  uint8_t sector_erase_cmd;
} SynaFlashIcInfo;

typedef struct {
  uint16_t vid;
  uint16_t pid;
  const uint8_t *init_hardcoded;
  size_t init_hardcoded_len;
  const uint8_t *init_clean_slate;
  size_t init_clean_slate_len;
  const uint8_t *reset_blob;
  size_t reset_blob_len;
  const uint8_t *db_write_enable;
  size_t db_write_enable_len;
} SynaPidBlobs;

const SynaSensorTypeInfo *syna_lookup_sensor_type(uint16_t sensor_type);
const uint8_t *syna_lookup_capture_prog(uint16_t major, uint16_t minor, uint16_t build,
                                        uint16_t u1, uint16_t dev_type, uint16_t a0,
                                        uint16_t a1, size_t *out_len);
const SynaDeviceInfo *syna_lookup_device_info(uint16_t major, uint16_t ver);
const SynaFlashIcInfo *syna_lookup_flash_ic(uint16_t jid0, uint16_t jid1, uint32_t size);
const SynaPidBlobs *syna_lookup_pid_blobs(uint16_t vid, uint16_t pid);
