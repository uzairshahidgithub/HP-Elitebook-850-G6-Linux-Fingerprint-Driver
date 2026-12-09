#pragma once

#include "syna_flash.h"
#include "syna_tables.h"
#include <stdint.h>
#include <stddef.h>

typedef enum {
  SYNA_CAPTURE_CALIBRATE = 1,
  SYNA_CAPTURE_IDENTIFY  = 2,
  SYNA_CAPTURE_ENROLL    = 3,
} SynaCaptureMode;

typedef enum {
  SYNA_MATCH_OK = 0,
  SYNA_MATCH_NO_MATCH,
  SYNA_MATCH_RETRY,
} SynaMatchOutcome;

typedef void (*SynaFingerStatusCallback)(gboolean present, gpointer user_data);

typedef struct {
  uint32_t timestamp;
  uint32_t build;
  uint8_t  major;
  uint8_t  minor;
  uint8_t  product;
  uint8_t  u1;
} SynaRomInfo;

typedef struct {
  SynaTls *tls;
  const SynaPidBlobs *blobs;
  uint16_t vid;
  uint16_t pid;
  char    *serial;

  SynaRomInfo rom_info;
  uint16_t real_device_type;
  uint16_t profile_type;
  char     device_name[64];

  const SynaSensorTypeInfo *type_info;
  const uint8_t *capture_prog;
  size_t   capture_prog_len;
  uint16_t lines_per_frame;
  uint16_t bytes_per_line;

  uint16_t key_calibration_line;
  uint16_t calibration_frames;
  uint16_t calibration_iterations;

  uint8_t *factory_calib_vals;
  size_t   factory_calib_vals_len;
  uint8_t *factory_calib_data;
  size_t   factory_calib_data_len;

  uint8_t *calib_data;
  size_t   calib_data_len;
} SynaSensor;

void syna_sensor_init(SynaSensor *s, SynaTls *tls, const SynaPidBlobs *blobs,
                      uint16_t vid, uint16_t pid, const char *serial);
void syna_sensor_clear(SynaSensor *s);

gboolean syna_sensor_get_rom_info(SynaTls *tls, SynaRomInfo *out, GError **error);
gboolean syna_sensor_open(SynaSensor *s, GError **error);
gboolean syna_sensor_reboot(SynaTls *tls);

gboolean syna_sensor_glow_start(SynaTls *tls, GError **error);
gboolean syna_sensor_glow_end(SynaTls *tls, GError **error);

gboolean syna_sensor_capture(SynaSensor *s, SynaCaptureMode mode,
                             SynaFingerStatusCallback status_callback,
                             gpointer status_user_data,
                             gboolean *retry_needed, GCancellable *cancellable,
                             GError **error);

gboolean syna_sensor_match(SynaSensor *s,
                           SynaMatchOutcome *outcome,
                           uint32_t *usrid_out, uint16_t *subtype_out,
                           GCancellable *cancellable, GError **error);

gboolean syna_sensor_enroll_create(SynaTls *tls, GError **error);
gboolean syna_sensor_enroll_end(SynaTls *tls, GError **error);
gboolean syna_sensor_enroll_step(SynaSensor *s, uint32_t *key_inout,
                                 uint8_t **tmpl_inout, size_t *tmpl_len_inout,
                                 uint8_t **tid_out, size_t *tid_len_out,
                                 gboolean *stage_passed,
                                 GCancellable *cancellable, GError **error);
