#define FP_COMPONENT "synaptics-hp"

#include <drivers_api.h>
#include <gmodule.h>
#include <glib-unix.h>
#include <pwd.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "syna_usb.h"
#include "syna_tls.h"
#include "syna_flash.h"
#include "syna_capture.h"
#include "syna_tables.h"
#include "syna_tudor.h"

typedef enum {
  SYNA_PROTO_VALIDITY = 1,
  SYNA_PROTO_TUDOR_NATIVE = 2,
  SYNA_PROTO_TUDOR_FALLBACK = 3,
} SynaProtoKind;

struct _FpiDeviceSynaHp {
  FpDevice      parent;

  SynaProtoKind proto;
  uint16_t      vid;
  uint16_t      pid;
  const SynaPidBlobs *blobs;

  SynaUsb       usb;
  SynaTls       tls;
  SynaSensor    sensor;
  SynaTudorInfo tudor;

  gboolean      usb_open;
  gboolean      usb_init_done;
  gboolean      tls_init_done;
  gboolean      tls_open;
  gboolean      sensor_open;

  GCancellable *op_cancel;
  GCancellable *bound_dev_cancel;
  gulong        dev_cancel_id;
};

typedef struct {
  GMainContext *context;
  FpDevice *device;
} SynaFingerReporter;

static void wait_ms_cancellable(GCancellable *cancellable, guint total_ms);
static void capture_finger_status(gboolean present, gpointer user_data);
static void post_enroll_progress(GMainContext *ctx, FpDevice *dev,
                                gint completed_stages, gint new_nr_stages,
                                GError *retry_err);

G_DECLARE_FINAL_TYPE(FpiDeviceSynaHp, fpi_device_syna_hp, FPI, DEVICE_SYNA_HP, FpDevice)
G_DEFINE_TYPE(FpiDeviceSynaHp, fpi_device_syna_hp, FP_TYPE_DEVICE)

static const FpIdEntry syna_hp_id_table[] = {
  /* HP EliteBook 850 G6 / 840 G6 / Validity 90-day-0xd51/0199/00b7 family */
  { .vid = 0x06cb, .pid = 0x00b7, .driver_data = SYNA_PROTO_VALIDITY },
  { .vid = 0x06cb, .pid = 0x009a, .driver_data = SYNA_PROTO_VALIDITY },
  { .vid = 0x138a, .pid = 0x00ab, .driver_data = SYNA_PROTO_VALIDITY },
  { .vid = 0x138a, .pid = 0x0090, .driver_data = SYNA_PROTO_VALIDITY },
  { .vid = 0x138a, .pid = 0x0097, .driver_data = SYNA_PROTO_VALIDITY },
  { .vid = 0x138a, .pid = 0x009d, .driver_data = SYNA_PROTO_VALIDITY },

  /* HP EliteBook 840 G8 / SoftPaq sp154167.exe Synaptics FS7600 Tudor family */
  { .vid = 0x06cb, .pid = 0x00c0, .driver_data = SYNA_PROTO_TUDOR_NATIVE },
  { .vid = 0x06cb, .pid = 0x00d8, .driver_data = SYNA_PROTO_TUDOR_NATIVE },
  { .vid = 0x06cb, .pid = 0x00c4, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x00df, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x00e9, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x00f0, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x0103, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x0104, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0x06cb, .pid = 0x0106, .driver_data = SYNA_PROTO_TUDOR_FALLBACK },
  { .vid = 0, .pid = 0, .driver_data = 0 }
};

static gint
syna_hp_usb_discover(GUsbDevice *usb_device)
{
  guint16 vid = g_usb_device_get_vid(usb_device);
  guint16 pid = g_usb_device_get_pid(usb_device);

  for (const FpIdEntry *e = syna_hp_id_table; e->vid != 0; e++) {
    if (e->vid == vid && e->pid == pid) {
      /* Built-in libfprint synaptics scores 50 for standard Tudor PIDs (00c4..0106).
       * Score 100 for Validity + missing Tudor PIDs (00c0, 00d8), and 40 as fallback
       * for PIDs already handled natively by upstream libfprint. */
      return (e->driver_data == SYNA_PROTO_TUDOR_FALLBACK) ? 40 : 100;
    }
  }
  return 0;
}

static uint32_t
username_to_uid(const char *username)
{
  if (username && username[0] != '\0') {
    struct passwd *pw = getpwnam(username);
    if (pw)
      return (uint32_t)pw->pw_uid;
  }
  return (uint32_t)getuid();
}

static char *
uid_to_username(uint32_t uid)
{
  struct passwd *pw = getpwuid((uid_t)uid);
  if (pw && pw->pw_name)
    return g_strdup(pw->pw_name);
  return g_strdup_printf("uid-%u", uid);
}

static gboolean
user_has_finger_subtype(SynaDbUser *user, uint16_t subtype, uint16_t *finger_dbid_out)
{
  if (!user || !user->fingers)
    return FALSE;
  for (guint i = 0; i < user->fingers->len; i++) {
    SynaDbFinger *finger = &g_array_index(user->fingers, SynaDbFinger, i);
    if (finger->subtype == subtype) {
      if (finger_dbid_out)
        *finger_dbid_out = finger->dbid;
      return TRUE;
    }
  }
  return FALSE;
}

static gboolean
user_has_finger_record(SynaDbUser *user, uint16_t finger_dbid, uint16_t subtype)
{
  if (!user || !user->fingers)
    return FALSE;
  for (guint i = 0; i < user->fingers->len; i++) {
    SynaDbFinger *finger = &g_array_index(user->fingers, SynaDbFinger, i);
    if (finger->dbid == finger_dbid && finger->subtype == subtype)
      return TRUE;
  }
  return FALSE;
}

static gboolean
enroll_slot_is_free(FpiDeviceSynaHp *self, uint32_t uid, uint16_t subtype,
                    gboolean *has_sensor_templates, gboolean *has_user_record,
                    GError **error)
{
  if (has_sensor_templates)
    *has_sensor_templates = FALSE;
  if (has_user_record)
    *has_user_record = FALSE;
  uint16_t stg_dbid = 0;
  GArray *user_ids = NULL;
  if (!syna_db_get_user_storage(&self->tls, "StgWindsor", &stg_dbid, &user_ids, error))
    return FALSE;
  if (stg_dbid == 0) {
    if (user_ids)
      g_array_free(user_ids, TRUE);
    return TRUE;
  }

  gboolean already_enrolled = FALSE;
  guint sensor_print_count = 0;
  guint current_user_print_count = 0;
  guint user_record_count = user_ids ? user_ids->len : 0;
  for (guint i = 0; user_ids && i < user_ids->len; i++) {
    uint16_t user_dbid = g_array_index(user_ids, uint16_t, i);
    SynaDbUser *user = NULL;
    if (!syna_db_get_user(&self->tls, user_dbid, &user, error)) {
      if (error && g_error_matches(*error, FP_DEVICE_ERROR,
                                   FP_DEVICE_ERROR_DATA_NOT_FOUND)) {
        g_clear_error(error);
        continue;
      }
      g_array_free(user_ids, TRUE);
      return FALSE;
    }
    if (!user)
      continue;

    if (user->fingers)
      sensor_print_count += user->fingers->len;
    if (user->fingers && user->fingers->len > 0 && has_sensor_templates)
      *has_sensor_templates = TRUE;
    uint32_t record_uid = syna_extract_uid_from_sid_bytes(user->sid_bytes, user->sid_len);
    if (record_uid == uid) {
      /* Keep an empty user record for reuse. Deletion is a tombstone in the
       * sensor DB and does not make its flash bytes available again. */
      if (has_user_record)
        *has_user_record = TRUE;
      if (user->fingers)
        current_user_print_count += user->fingers->len;
      if (user_has_finger_subtype(user, subtype, NULL))
        already_enrolled = TRUE;
    }
    syna_db_user_free(user);
  }
  if (user_ids)
    g_array_free(user_ids, TRUE);

  SynaDbInfo info;
  if (!syna_db_get_info(&self->tls, &info, error))
    return FALSE;
  fp_warn("Enrollment storage inventory: free=%u of %u bytes (used=%u); total DB objects including deleted=%u; root entries=%u; listed user records=%u; stored finger templates=%u; current-user templates=%u",
          info.free, info.total, info.used, info.records, info.root_count, user_record_count,
          sensor_print_count, current_user_print_count);

  /* Deleted DB objects consume flash history even after their finger entry is
   * gone. Rebuild the dedicated template partition only when space is low and
   * the driver can prove the complete live tree contains no templates. */
  if (!already_enrolled && info.free < 32u * 1024u) {
    gboolean reclaimed = FALSE;
    gboolean modified = FALSE;
    GError *cleanup_error = NULL;
    if (!syna_db_reclaim_deleted_if_empty(&self->tls, self->blobs,
                                          &reclaimed, &modified,
                                          &cleanup_error)) {
      if (modified) {
        if (cleanup_error)
          g_propagate_error(error, cleanup_error);
        else
          g_set_error_literal(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                              "Sensor database recovery started but did not complete");
        return FALSE;
      }
      fp_warn("Automatic deleted-record cleanup was skipped after a non-destructive inspection error: %s",
              cleanup_error ? cleanup_error->message : "unknown database inspection error");
      g_clear_error(&cleanup_error);
    } else if (reclaimed) {
      if (has_user_record)
        *has_user_record = FALSE;
      user_record_count = 0;
      sensor_print_count = 0;
      current_user_print_count = 0;
      if (!syna_db_get_info(&self->tls, &info, error))
        return FALSE;
    }
  }

  if (already_enrolled) {
    g_set_error_literal(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_DUPLICATE,
                        "This finger position is already enrolled. Remove it before enrolling it again.");
    return FALSE;
  }
  return TRUE;
}

static gboolean
enroll_storage_fits(FpiDeviceSynaHp *self, size_t tmpl_len, size_t tid_len,
                    gboolean has_user_record, gboolean exact, GError **error)
{
  SynaDbInfo info;
  if (!syna_db_get_info(&self->tls, &info, error))
    return FALSE;

  /* Finger record: template + sensor ID + 48-byte wrapper + 64-byte DB overhead.
   * A first enrollment also needs a 76-byte SID user record plus DB overhead. */
  const size_t user_record_need = has_user_record ? 0 : 140;
  const size_t required = tmpl_len + tid_len + 112 + user_record_need;
  if (info.free >= required)
    return TRUE;

  g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_FULL,
              exact
                ? "Sensor shared fingerprint database full (free=%u of %u bytes, need=%zu; total DB objects including deleted=%u, root entries=%u); no fingerprint was saved"
                : "Sensor shared fingerprint database full (free=%u of %u bytes, need at least %zu; total DB objects including deleted=%u, root entries=%u); enrollment stopped before collecting the remaining touches",
              info.free, info.total, required, info.records, info.root_count);
  return FALSE;
}

static gboolean
enroll_reject_duplicate_capture(FpiDeviceSynaHp *self, GMainContext *ctx, FpDevice *dev,
                                GError **error)
{
  const guint max_attempts = 8;
  for (guint attempt = 0; attempt < max_attempts; attempt++) {
    gboolean retry_needed = FALSE;
    syna_sensor_glow_start(&self->tls, NULL);
    SynaFingerReporter reporter = { ctx, dev };
    gboolean captured = syna_sensor_capture(&self->sensor, SYNA_CAPTURE_IDENTIFY,
                                             capture_finger_status, &reporter,
                                             &retry_needed, self->op_cancel, error);
    syna_sensor_glow_end(&self->tls, NULL);
    if (!captured)
      return FALSE;
    if (retry_needed) {
      post_enroll_progress(ctx, dev, 0, 0,
                           fpi_device_retry_new(FP_DEVICE_RETRY_CENTER_FINGER));
      wait_ms_cancellable(self->op_cancel, 300);
      continue;
    }

    SynaMatchOutcome outcome = SYNA_MATCH_NO_MATCH;
    uint32_t matched_user = 0;
    uint16_t matched_subtype = 0;
    if (!syna_sensor_match(&self->sensor, &outcome, &matched_user, &matched_subtype,
                           self->op_cancel, error))
      return FALSE;
    if (outcome == SYNA_MATCH_OK) {
      g_set_error_literal(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_DUPLICATE,
                          "This finger already matches a fingerprint stored on the reader. Remove that enrollment before adding this finger again.");
      return FALSE;
    }
    if (outcome == SYNA_MATCH_NO_MATCH) {
      post_enroll_progress(ctx, dev, 0, 0,
                           fpi_device_retry_new(FP_DEVICE_RETRY_REMOVE_FINGER));
      wait_ms_cancellable(self->op_cancel, 300);
      return TRUE;
    }

    post_enroll_progress(ctx, dev, 0, 0,
                         fpi_device_retry_new(FP_DEVICE_RETRY_CENTER_FINGER));
    wait_ms_cancellable(self->op_cancel, 300);
  }

  g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
              "Could not check whether this finger is already enrolled after %u scans; clean and dry the sensor, then retry",
              max_attempts);
  return FALSE;
}

/* extract_uid_from_sid replaced by syna_extract_uid_from_sid_bytes() in syna_flash.c */

static void
syna_hp_unbind_cancellable(FpiDeviceSynaHp *self)
{
  if (self->dev_cancel_id != 0 && self->bound_dev_cancel) {
    g_signal_handler_disconnect(self->bound_dev_cancel, self->dev_cancel_id);
    self->dev_cancel_id = 0;
  }
  g_clear_object(&self->bound_dev_cancel);
  g_clear_object(&self->op_cancel);
}

static void
syna_hp_bind_cancellable(FpiDeviceSynaHp *self)
{
  FpDevice *dev = FP_DEVICE(self);
  syna_hp_unbind_cancellable(self);

  GCancellable *dev_cancel = fpi_device_get_cancellable(dev);
  self->op_cancel = g_cancellable_new();

  if (dev_cancel) {
    self->bound_dev_cancel = g_object_ref(dev_cancel);
    if (g_cancellable_is_cancelled(dev_cancel)) {
      g_cancellable_cancel(self->op_cancel);
    } else {
      self->dev_cancel_id = g_signal_connect_swapped(dev_cancel, "cancelled",
                                                     G_CALLBACK(g_cancellable_cancel),
                                                     self->op_cancel);
    }
  }
}

static void
syna_hp_cancel(FpDevice *device)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(device);
  if (self->op_cancel)
    g_cancellable_cancel(self->op_cancel);
}

/* -------------------- PROBE -------------------- */

typedef struct {
  char *device_id;
  char *device_name;
} ProbeResult;

static void
probe_result_free(gpointer p)
{
  ProbeResult *r = p;
  if (!r)
    return;
  g_free(r->device_id);
  g_free(r->device_name);
  g_free(r);
}

static void
probe_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
             GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  FpDevice *dev = FP_DEVICE(self);
  GError *error = NULL;

  GUsbDevice *udev = fpi_device_get_usb_device(dev);
  self->vid = g_usb_device_get_vid(udev);
  self->pid = g_usb_device_get_pid(udev);
  self->proto = (SynaProtoKind)fpi_device_get_driver_data(dev);
  self->blobs = syna_lookup_pid_blobs(self->vid, self->pid);

  syna_usb_init(&self->usb, udev);
  syna_tls_init(&self->tls, &self->usb);
  self->tls_init_done = TRUE;

  if (!syna_usb_open_interface(&self->usb, TRUE, &error)) {
    syna_tls_clear(&self->tls);
    syna_usb_clear(&self->usb);
    self->tls_init_done = FALSE;
    g_task_return_error(task, error);
    return;
  }

  ProbeResult *res = g_new0(ProbeResult, 1);
  gboolean ok = FALSE;

  if (self->proto == SYNA_PROTO_VALIDITY) {
    SynaRomInfo rom;
    if (!syna_sensor_get_rom_info(&self->tls, &rom, &error)) {
      g_clear_error(&error);
      if (syna_usb_reset_device(&self->usb, &error) &&
          syna_sensor_get_rom_info(&self->tls, &rom, &error)) {
        ok = TRUE;
      }
    } else {
      ok = TRUE;
    }
    if (ok) {
      const SynaDeviceInfo *dinfo = syna_lookup_device_info(rom.major, rom.product);
      res->device_id = g_strdup_printf("%04x:%04x-%u.%u-%u",
                                       self->vid, self->pid,
                                       rom.major, rom.minor, rom.build);
      res->device_name = g_strdup_printf("Synaptics Fingerprint Reader (%s)",
                                         dinfo ? dinfo->name : "Validity");
    }
  } else {
    SynaTudorInfo tudor;
    if (syna_tudor_probe(&self->usb, self->pid, &tudor, &error)) {
      ok = TRUE;
      res->device_id = g_strdup_printf("%04x:%04x-%u.%u-%u",
                                       self->vid, self->pid,
                                       tudor.fw_major, tudor.fw_minor, tudor.build_num);
      res->device_name = g_strdup_printf("Synaptics FS7600 Tudor (06CB:%04X)", self->pid);
    }
  }

  syna_usb_close_interface(&self->usb);
  syna_tls_clear(&self->tls);
  syna_usb_clear(&self->usb);
  self->tls_init_done = FALSE;

  if (!ok) {
    if (error)
      fp_warn("Probe for %04x:%04x failed: %s", self->vid, self->pid, error->message);
    probe_result_free(res);
    g_task_return_error(task, error);
    return;
  }

  g_task_return_pointer(task, res, probe_result_free);
}

static void
probe_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  FpDevice *dev = FP_DEVICE(source_object);
  GError *error = NULL;
  ProbeResult *r = g_task_propagate_pointer(G_TASK(res), &error);

  if (error) {
    fpi_device_probe_complete(dev, NULL, NULL, error);
    return;
  }
  fpi_device_probe_complete(dev, r->device_id, r->device_name, NULL);
  probe_result_free(r);
}

static void
syna_hp_probe(FpDevice *device)
{
  GTask *task = g_task_new(device, NULL, probe_done, NULL);
  g_task_run_in_thread(task, probe_worker);
  g_object_unref(task);
}

/* -------------------- OPEN & CLOSE -------------------- */

static gboolean
syna_validity_send_init(SynaUsb *usb, const SynaPidBlobs *blobs, GError **error)
{
  static const uint8_t cmd01[1] = { 0x01 };
  static const uint8_t cmd19[1] = { 0x19 };
  static const uint8_t cmd43[2] = { 0x43, 0x02 };
  uint8_t *rsp = NULL;
  size_t rsp_len = 0;

  if (!syna_usb_cmd(usb, cmd01, sizeof(cmd01), &rsp, &rsp_len, NULL, error))
    return FALSE;
  gboolean ok = syna_check_status(rsp, rsp_len, "send_init(01)", error);
  g_free(rsp);
  if (!ok)
    return FALSE;

  rsp = NULL; rsp_len = 0;
  if (!syna_usb_cmd(usb, cmd19, sizeof(cmd19), &rsp, &rsp_len, NULL, error))
    return FALSE;
  ok = syna_check_status(rsp, rsp_len, "send_init(19)", error);
  g_free(rsp);
  if (!ok)
    return FALSE;

  rsp = NULL; rsp_len = 0;
  if (!syna_usb_cmd(usb, cmd43, sizeof(cmd43), &rsp, &rsp_len, NULL, error))
    return FALSE;
  uint16_t fw_st = syna_rsp_status(rsp, rsp_len);
  g_free(rsp);

  if (blobs && blobs->init_hardcoded && blobs->init_hardcoded_len > 0) {
    rsp = NULL; rsp_len = 0;
    if (!syna_usb_cmd(usb, blobs->init_hardcoded, blobs->init_hardcoded_len,
                      &rsp, &rsp_len, NULL, error))
      return FALSE;
    ok = syna_check_status(rsp, rsp_len, "send_init(init_hardcoded)", error);
    g_free(rsp);
    if (!ok)
      return FALSE;
  }

  if (fw_st != 0 && blobs && blobs->init_clean_slate && blobs->init_clean_slate_len > 0) {
    rsp = NULL; rsp_len = 0;
    if (!syna_usb_cmd(usb, blobs->init_clean_slate, blobs->init_clean_slate_len,
                      &rsp, &rsp_len, NULL, error))
      return FALSE;
    g_free(rsp);
  }

  return TRUE;
}

static void
wait_ms_cancellable(GCancellable *cancellable, guint total_ms)
{
  guint waited = 0;

  while (waited < total_ms) {
    if (cancellable && g_cancellable_is_cancelled(cancellable))
      break;
    guint step = MIN(25U, total_ms - waited);
    g_usleep((gulong)step * 1000UL);
    waited += step;
  }
}

typedef struct {
  FpDevice *device;
  FpFingerStatusFlags status;
} FingerStatusUpdate;

static gboolean
apply_finger_status(gpointer user_data)
{
  FingerStatusUpdate *update = user_data;
  fpi_device_report_finger_status(update->device, update->status);
  return G_SOURCE_REMOVE;
}

static void
finger_status_update_free(gpointer user_data)
{
  FingerStatusUpdate *update = user_data;
  g_clear_object(&update->device);
  g_free(update);
}

static void
post_finger_status(GMainContext *context, FpDevice *device, gboolean present)
{
  if (!context || !device)
    return;

  FingerStatusUpdate *update = g_new0(FingerStatusUpdate, 1);
  update->device = g_object_ref(device);
  update->status = present ? FP_FINGER_STATUS_PRESENT : FP_FINGER_STATUS_NEEDED;

  /* Keep contact visible long enough for desktop clients to paint the live state. */
  GSource *source = present ? g_idle_source_new() : g_timeout_source_new(140);
  g_source_set_priority(source, G_PRIORITY_DEFAULT);
  g_source_set_callback(source, apply_finger_status, update, finger_status_update_free);
  g_source_attach(source, context);
  g_source_unref(source);
}

static void
capture_finger_status(gboolean present, gpointer user_data)
{
  SynaFingerReporter *reporter = user_data;
  post_finger_status(reporter->context, reporter->device, present);
}

static gboolean
open_validity(FpiDeviceSynaHp *self, GError **error)
{
  GUsbDevice *udev = fpi_device_get_usb_device(FP_DEVICE(self));
  gchar *serial = NULL;
  if (g_usb_device_get_serial_number_index(udev) != 0)
    serial = g_usb_device_get_string_descriptor(udev, g_usb_device_get_serial_number_index(udev), NULL);
  if (!serial)
    serial = g_strdup_printf("%04x:%04x", self->vid, self->pid);

  syna_usb_init(&self->usb, udev);
  self->usb_init_done = TRUE;
  syna_tls_init(&self->tls, &self->usb);
  self->tls_init_done = TRUE;

  if (!syna_usb_open_interface(&self->usb, TRUE, error)) {
    g_free(serial);
    return FALSE;
  }
  self->usb_open = TRUE;

  if (!syna_validity_send_init(&self->usb, self->blobs, error)) {
    g_clear_error(error);
    if (!syna_usb_reset_device(&self->usb, error)) {
      g_free(serial);
      return FALSE;
    }
    syna_usb_drain_int(&self->usb, 20);
    if (!syna_validity_send_init(&self->usb, self->blobs, error)) {
      g_free(serial);
      return FALSE;
    }
  }

  /* Read Partition 1 (TLS identity partition) in plaintext before opening TLS */
  SynaFlashInfo finfo;
  if (!syna_flash_get_info(&self->tls, &finfo, error)) {
    g_clear_error(error);
    if (!syna_usb_reset_device(&self->usb, error)) {
      g_free(serial);
      return FALSE;
    }
    syna_usb_drain_int(&self->usb, 20);
    if (!syna_flash_get_info(&self->tls, &finfo, error)) {
      g_free(serial);
      return FALSE;
    }
  }

  uint8_t *p1_buf = NULL;
  size_t p1_len = 0;
  gboolean have_p1 = FALSE;
  for (size_t i = 0; i < finfo.num_partitions; i++) {
    if (finfo.partitions[i].id == 1) {
      have_p1 = syna_flash_read_all(&self->tls, 1, 0, finfo.partitions[i].size,
                                    &p1_buf, &p1_len, error);
      break;
    }
  }
  syna_flash_info_free(&finfo);

  if (!have_p1) {
    if (error && !*error)
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND,
                  "Flash partition 1 missing on 06CB:%04x (sensor uninitialized)", self->pid);
    g_free(serial);
    return FALSE;
  }

  gboolean parsed = syna_tls_parse_flash(&self->tls, p1_buf, p1_len, error);
  g_free(p1_buf);
  if (!parsed) {
    g_free(serial);
    return FALSE;
  }

  if (!syna_tls_open(&self->tls, self->op_cancel, error)) {
    g_free(serial);
    return FALSE;
  }
  self->tls_open = TRUE;

  syna_sensor_init(&self->sensor, &self->tls, self->blobs, self->vid, self->pid, serial);
  g_free(serial);

  if (!syna_sensor_open(&self->sensor, error))
    return FALSE;

  self->sensor_open = TRUE;
  return TRUE;
}

static void
cleanup_session(FpiDeviceSynaHp *self)
{
  if (self->sensor_open) {
    syna_sensor_clear(&self->sensor);
    self->sensor_open = FALSE;
  }
  if (self->tls_open || self->tls_init_done) {
    syna_tls_clear(&self->tls);
    self->tls_open = FALSE;
    self->tls_init_done = FALSE;
  }
  if (self->usb_init_done) {
    syna_usb_clear(&self->usb);
    self->usb_open = FALSE;
    self->usb_init_done = FALSE;
  }
}

static void
open_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
            GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  GUsbDevice *udev = fpi_device_get_usb_device(FP_DEVICE(self));
  GError *error = NULL;

  self->vid = g_usb_device_get_vid(udev);
  self->pid = g_usb_device_get_pid(udev);
  self->proto = (SynaProtoKind)fpi_device_get_driver_data(FP_DEVICE(self));
  self->blobs = syna_lookup_pid_blobs(self->vid, self->pid);

  if (self->proto == SYNA_PROTO_VALIDITY) {
    if (!open_validity(self, &error)) {
      if (error)
        fp_warn("Open for %04x:%04x failed: %s", self->vid, self->pid, error->message);
      cleanup_session(self);
      g_task_return_error(task, error);
      return;
    }
  } else {
    syna_usb_init(&self->usb, udev);
    self->usb_init_done = TRUE;
    if (!syna_usb_open_interface(&self->usb, FALSE, &error)) {
      if (error)
        fp_warn("Open for %04x:%04x failed: %s", self->vid, self->pid, error->message);
      cleanup_session(self);
      g_task_return_error(task, error);
      return;
    }
    self->usb_open = TRUE;
    if (!syna_tudor_open(&self->usb, self->pid, &self->tudor, &error)) {
      cleanup_session(self);
      g_task_return_error(task, error);
      return;
    }
  }

  g_task_return_boolean(task, TRUE);
}

static void
open_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  GError *error = NULL;
  g_task_propagate_boolean(G_TASK(res), &error);
  syna_hp_unbind_cancellable(self);
  fpi_device_open_complete(FP_DEVICE(self), error);
}

static void
syna_hp_open(FpDevice *device)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(device);
  syna_hp_bind_cancellable(self);
  GTask *task = g_task_new(device, self->op_cancel, open_done, NULL);
  g_task_run_in_thread(task, open_worker);
  g_object_unref(task);
}

static void
close_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
             GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  cleanup_session(self);
  g_task_return_boolean(task, TRUE);
}

static void
close_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  GError *error = NULL;
  g_task_propagate_boolean(G_TASK(res), &error);
  fpi_device_close_complete(FP_DEVICE(source_object), error);
}

static void
syna_hp_close(FpDevice *device)
{
  GTask *task = g_task_new(device, NULL, close_done, NULL);
  g_task_run_in_thread(task, close_worker);
  g_object_unref(task);
}

/* -------------------- VERIFY & IDENTIFY -------------------- */

typedef struct {
  FpiMatchResult outcome;
  FpPrint       *matched_print;
  GError        *report_err;
} MatchTaskResult;

static void
match_task_result_free(gpointer p)
{
  MatchTaskResult *r = p;
  if (!r)
    return;
  g_clear_object(&r->matched_print);
  g_clear_error(&r->report_err);
  g_free(r);
}

static gboolean
match_print_against_chip(FpiDeviceSynaHp *self, FpPrint *candidate,
                         uint32_t matched_user_dbid, uint16_t matched_subtype,
                         uint32_t *cached_uid, gboolean *have_cached_uid)
{
  g_autoptr(GVariant) fpi_data = NULL;
  g_object_get(candidate, "fpi-data", &fpi_data, NULL);

  if (fpi_data && g_variant_is_of_type(fpi_data, G_VARIANT_TYPE("(yqqq)"))) {
    guint8 ver = 0;
    guint16 u_dbid = 0, f_dbid = 0, sub = 0;
    g_variant_get(fpi_data, "(yqqq)", &ver, &u_dbid, &f_dbid, &sub);
    (void)ver;
    (void)f_dbid;
    if ((uint32_t)u_dbid == matched_user_dbid && (uint16_t)sub == matched_subtype)
      return TRUE;
  }

  /* Fallback: resolve Windows SID -> Linux UID + finger subtype */
  if (!*have_cached_uid) {
    SynaDbUser *usr = NULL;
    if (syna_db_get_user(&self->tls, (uint16_t)matched_user_dbid, &usr, NULL) && usr) {
      *cached_uid = syna_extract_uid_from_sid_bytes(usr->sid_bytes, usr->sid_len);
      *have_cached_uid = TRUE;
      syna_db_user_free(usr);
    }
  }

  if (*have_cached_uid) {
    uint32_t cand_uid = username_to_uid(fp_print_get_username(candidate));
    uint16_t cand_sub = syna_fp_finger_to_subtype(fp_print_get_finger(candidate));
    if (cand_uid == *cached_uid && cand_sub == matched_subtype)
      return TRUE;
  }

  return FALSE;
}

static void
match_worker(GTask *task, gpointer source_object, gpointer task_data,
             GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  gboolean is_identify = GPOINTER_TO_INT(task_data);
  GError *error = NULL;
  MatchTaskResult *res = g_new0(MatchTaskResult, 1);
  res->outcome = FPI_MATCH_FAIL;

  if (!self->sensor_open) {
    match_task_result_free(res);
    g_task_return_error(task, g_error_new_literal(FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_OPEN,
                                                  "Device is not open"));
    return;
  }

  gboolean retry_needed = FALSE;
  syna_sensor_glow_start(&self->tls, NULL);
  SynaFingerReporter reporter = { g_task_get_context(task), FP_DEVICE(self) };
  gboolean cap_ok = syna_sensor_capture(&self->sensor, SYNA_CAPTURE_IDENTIFY,
                                        capture_finger_status, &reporter,
                                        &retry_needed, self->op_cancel, &error);
  syna_sensor_glow_end(&self->tls, NULL);

  if (!cap_ok) {
    match_task_result_free(res);
    g_task_return_error(task, error);
    return;
  }

  if (retry_needed) {
    wait_ms_cancellable(self->op_cancel, 250);
    res->outcome = FPI_MATCH_ERROR;
    res->report_err = fpi_device_retry_new(FP_DEVICE_RETRY_CENTER_FINGER);
    g_task_return_pointer(task, res, match_task_result_free);
    return;
  }

  SynaMatchOutcome chip_outcome = SYNA_MATCH_NO_MATCH;
  uint32_t usrid = 0;
  uint16_t subtype = 0;

  if (!syna_sensor_match(&self->sensor, &chip_outcome, &usrid, &subtype,
                         self->op_cancel, &error)) {
    match_task_result_free(res);
    g_task_return_error(task, error);
    return;
  }

  if (chip_outcome == SYNA_MATCH_RETRY) {
    wait_ms_cancellable(self->op_cancel, 250);
    res->outcome = FPI_MATCH_ERROR;
    res->report_err = fpi_device_retry_new(FP_DEVICE_RETRY_CENTER_FINGER);
    g_task_return_pointer(task, res, match_task_result_free);
    return;
  }

  if (chip_outcome == SYNA_MATCH_NO_MATCH) {
    res->outcome = FPI_MATCH_FAIL;
    g_task_return_pointer(task, res, match_task_result_free);
    return;
  }

  uint32_t cached_uid = 0;
  gboolean have_cached_uid = FALSE;

  if (is_identify) {
    GPtrArray *prints = NULL;
    fpi_device_get_identify_data(FP_DEVICE(self), &prints);
    if (prints) {
      for (guint i = 0; i < prints->len; i++) {
        FpPrint *cand = g_ptr_array_index(prints, i);
        if (match_print_against_chip(self, cand, usrid, subtype,
                                     &cached_uid, &have_cached_uid)) {
          res->outcome = FPI_MATCH_SUCCESS;
          res->matched_print = g_object_ref(cand);
          break;
        }
      }
    }
  } else {
    FpPrint *expected = NULL;
    fpi_device_get_verify_data(FP_DEVICE(self), &expected);
    if (expected && match_print_against_chip(self, expected, usrid, subtype,
                                             &cached_uid, &have_cached_uid)) {
      res->outcome = FPI_MATCH_SUCCESS;
      res->matched_print = g_object_ref(expected);
    }
  }

  g_task_return_pointer(task, res, match_task_result_free);
}

static void
verify_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  FpDevice *dev = FP_DEVICE(self);
  GError *error = NULL;
  MatchTaskResult *r = g_task_propagate_pointer(G_TASK(res), &error);
  syna_hp_unbind_cancellable(self);

  if (error) {
    fpi_device_verify_complete(dev, error);
    return;
  }

  fpi_device_verify_report(dev, r->outcome, r->matched_print,
                           r->report_err ? g_steal_pointer(&r->report_err) : NULL);
  match_task_result_free(r);
  fpi_device_verify_complete(dev, NULL);
}

static void
identify_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  FpDevice *dev = FP_DEVICE(self);
  GError *error = NULL;
  MatchTaskResult *r = g_task_propagate_pointer(G_TASK(res), &error);
  syna_hp_unbind_cancellable(self);

  if (error) {
    fpi_device_identify_complete(dev, error);
    return;
  }

  fpi_device_identify_report(dev, r->matched_print, NULL,
                             r->report_err ? g_steal_pointer(&r->report_err) : NULL);
  match_task_result_free(r);
  fpi_device_identify_complete(dev, NULL);
}

static void
syna_hp_verify(FpDevice *device)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(device);
  syna_hp_bind_cancellable(self);
  GTask *task = g_task_new(device, self->op_cancel, verify_done, NULL);
  g_task_set_task_data(task, GINT_TO_POINTER(FALSE), NULL);
  g_task_run_in_thread(task, match_worker);
  g_object_unref(task);
}

static void
syna_hp_identify(FpDevice *device)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(device);
  syna_hp_bind_cancellable(self);
  GTask *task = g_task_new(device, self->op_cancel, identify_done, NULL);
  g_task_set_task_data(task, GINT_TO_POINTER(TRUE), NULL);
  g_task_run_in_thread(task, match_worker);
  g_object_unref(task);
}

/* -------------------- ENROLL -------------------- */

typedef struct {
  FpDevice *device;
  gint      completed_stages;
  gint      new_nr_stages;
  GError   *retry_error;
} EnrollProgressMsg;

static gboolean
dispatch_enroll_progress(gpointer data)
{
  EnrollProgressMsg *m = data;
  if (m->new_nr_stages > 0)
    fpi_device_set_nr_enroll_stages(m->device, m->new_nr_stages);
  fpi_device_enroll_progress(m->device, m->completed_stages, NULL,
                             m->retry_error ? g_steal_pointer(&m->retry_error) : NULL);
  g_object_unref(m->device);
  g_free(m);
  return G_SOURCE_REMOVE;
}

static void
post_enroll_progress(GMainContext *ctx, FpDevice *dev,
                     gint completed_stages, gint new_nr_stages, GError *retry_err)
{
  EnrollProgressMsg *m = g_new0(EnrollProgressMsg, 1);
  m->device = g_object_ref(dev);
  m->completed_stages = completed_stages;
  m->new_nr_stages = new_nr_stages;
  m->retry_error = retry_err;
  g_main_context_invoke_full(ctx, G_PRIORITY_DEFAULT, dispatch_enroll_progress, m, NULL);
}

static void
enroll_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
              GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  FpDevice *dev = FP_DEVICE(self);
  GMainContext *ctx = g_task_get_context(task);
  GError *error = NULL;

  if (!self->sensor_open) {
    g_task_return_error(task, g_error_new_literal(FP_DEVICE_ERROR, FP_DEVICE_ERROR_NOT_OPEN,
                                                  "Device is not open"));
    return;
  }

  FpPrint *print = NULL;
  fpi_device_get_enroll_data(dev, &print);
  const char *username = fp_print_get_username(print);
  FpFinger finger = fp_print_get_finger(print);
  uint32_t uid = username_to_uid(username);
  uint16_t subtype = syna_fp_finger_to_subtype(finger);
  gboolean has_sensor_templates = FALSE;
  gboolean has_user_record = FALSE;

  if (!enroll_slot_is_free(self, uid, subtype, &has_sensor_templates,
                           &has_user_record, &error)) {
    g_task_return_error(task, error);
    return;
  }

  if (has_sensor_templates &&
      !enroll_reject_duplicate_capture(self, ctx, dev, &error)) {
    g_task_return_error(task, error);
    return;
  }

  if (!syna_sensor_enroll_create(&self->tls, &error)) {
    g_task_return_error(task, error);
    return;
  }

  uint32_t key = 0;
  uint8_t *tmpl = NULL;
  size_t tmpl_len = 0;
  uint8_t *tid = NULL;
  size_t tid_len = 0;
  gint nr_stages = 8;
  gint stage = 0;
  gint consec_retries = 0;
  const gint max_stages = 16;
  const gint max_consec_retries = 15;

  while (!tid) {
    if (g_cancellable_is_cancelled(self->op_cancel)) {
      g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Enrollment cancelled");
      break;
    }

    gboolean retry_needed = FALSE;
    syna_sensor_glow_start(&self->tls, NULL);
    SynaFingerReporter reporter = { ctx, dev };
    if (!syna_sensor_capture(&self->sensor, SYNA_CAPTURE_ENROLL,
                             capture_finger_status, &reporter, &retry_needed,
                             self->op_cancel, &error)) {
      syna_sensor_glow_end(&self->tls, NULL);
      break;
    }

    gboolean step_ok = FALSE;
    if (!retry_needed &&
        !syna_sensor_enroll_step(&self->sensor, &key, &tmpl, &tmpl_len,
                                 &tid, &tid_len, &step_ok, self->op_cancel, &error)) {
      syna_sensor_glow_end(&self->tls, NULL);
      break;
    }

    syna_sensor_glow_end(&self->tls, NULL);

    if (retry_needed || !step_ok) {
      consec_retries++;
      fp_warn("Enrollment sample not accepted (retry %d/%d, stage %d)",
              consec_retries, max_consec_retries, stage);
      if (consec_retries >= max_consec_retries) {
        g_set_error(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                    "Enrollment aborted after %d unreadable samples; place the same finger flat when prompted",
                    consec_retries);
        break;
      }
      post_enroll_progress(ctx, dev, stage, 0,
                           fpi_device_retry_new(FP_DEVICE_RETRY_CENTER_FINGER));
      wait_ms_cancellable(self->op_cancel, 450);
      continue;
    }

    consec_retries = 0;
    stage++;
    if (tid) {
      break;
    }

    if (stage >= max_stages) {
      g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                          "Enrollment failed to converge after maximum touches");
      break;
    }

    gint bump_nr = (stage >= nr_stages) ? (stage + 1) : 0;
    if (bump_nr > 0)
      nr_stages = bump_nr;
    post_enroll_progress(ctx, dev, stage, bump_nr, NULL);
    if (tmpl && tmpl_len > 0 &&
        !enroll_storage_fits(self, tmpl_len, tid ? tid_len : 0,
                             has_user_record, tid != NULL, &error))
      break;
    /* Pause briefly with LED off so the user lifts before the next touch capture arms. */
    wait_ms_cancellable(self->op_cancel, 250);
  }

  syna_sensor_glow_end(&self->tls, NULL);

  if (error || !tid || !tmpl) {
    syna_sensor_enroll_end(&self->tls, NULL);
    syna_usb_drain_int(&self->usb, 50);
    g_free(tmpl);
    g_free(tid);
    if (!error)
      g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                          "Missing final enrollment template");
    g_task_return_error(task, error);
    return;
  }

  /* Close active enrollment before writing DB record */
  if (!syna_sensor_enroll_end(&self->tls, &error)) {
    g_free(tmpl);
    g_free(tid);
    g_task_return_error(task, error);
    return;
  }

  uint16_t stg_dbid = 0;
  uint16_t user_dbid = 0;
  uint16_t finger_dbid = 0;
  SynaDbUser *usr = NULL;

  if (!syna_db_get_user_storage(&self->tls, "StgWindsor", &stg_dbid, NULL, &error))
    goto db_err;

  if (!syna_db_lookup_user(&self->tls, stg_dbid, uid, &usr, &error))
    goto db_err;

  if (usr) {
    user_dbid = usr->dbid;
    if (user_has_finger_subtype(usr, subtype, NULL)) {
      g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_DUPLICATE,
                          "This finger position became enrolled during the operation. Remove it before enrolling it again.");
      goto db_err;
    }
    if (!enroll_storage_fits(self, tmpl_len, tid_len, TRUE, TRUE, &error))
      goto db_err;
    syna_db_user_free(usr);
    usr = NULL;
  } else {
    if (!enroll_storage_fits(self, tmpl_len, tid_len, FALSE, TRUE, &error))
      goto db_err;
    if (!syna_db_new_user(&self->tls, self->blobs, stg_dbid, uid, &user_dbid, &error))
      goto db_err;
  }

  if (!syna_db_new_finger(&self->tls, self->blobs, stg_dbid, user_dbid, subtype,
                          tmpl, tmpl_len, tid, tid_len, &finger_dbid, &error))
    goto db_err;

  /* Consume the DB notification interrupt emitted after flash template storage. */
  syna_usb_drain_int(&self->usb, 500);

  fpi_print_set_type(print, FPI_PRINT_RAW);
  fpi_print_set_device_stored(print, TRUE);
  g_object_set(print, "fpi-data",
               g_variant_new("(yqqq)", (guint8)1, user_dbid, finger_dbid, subtype),
               NULL);

  g_free(tmpl);
  g_free(tid);
  post_enroll_progress(ctx, dev, stage, stage, NULL);
  g_task_return_pointer(task, g_object_ref(print), g_object_unref);
  return;

db_err:
  /* Keep a newly-created empty account record after a failed template write.
   * Removing it only creates a deleted DB object; enrollment can reuse it. */
  if (usr)
    syna_db_user_free(usr);
  g_free(tmpl);
  g_free(tid);
  g_task_return_error(task, error);
}

static void
enroll_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  GError *error = NULL;
  FpPrint *print = g_task_propagate_pointer(G_TASK(res), &error);
  syna_hp_unbind_cancellable(self);
  fpi_device_enroll_complete(FP_DEVICE(self), print, error);
}

static void
syna_hp_enroll(FpDevice *device)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(device);
  syna_hp_bind_cancellable(self);
  fpi_device_set_nr_enroll_stages(device, 8);
  GTask *task = g_task_new(device, self->op_cancel, enroll_done, NULL);
  g_task_run_in_thread(task, enroll_worker);
  g_object_unref(task);
}

/* -------------------- STORAGE: LIST, DELETE, CLEAR -------------------- */

static void
list_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
            GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  GError *error = NULL;

  GPtrArray *prints = g_ptr_array_new_with_free_func(g_object_unref);
  uint16_t stg_dbid = 0;
  GArray *user_ids = NULL;

  if (!syna_db_get_user_storage(&self->tls, "StgWindsor", &stg_dbid, &user_ids, &error)) {
    if (g_error_matches(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND)) {
      g_clear_error(&error);
      g_task_return_pointer(task, prints, (GDestroyNotify)g_ptr_array_unref);
      return;
    }
    g_ptr_array_unref(prints);
    g_task_return_error(task, error);
    return;
  }

  for (guint i = 0; user_ids && i < user_ids->len; i++) {
    uint16_t user_dbid = g_array_index(user_ids, uint16_t, i);
    SynaDbUser *usr = NULL;
    if (!syna_db_get_user(&self->tls, user_dbid, &usr, NULL) || !usr)
      continue;

    uint32_t uid = syna_extract_uid_from_sid_bytes(usr->sid_bytes, usr->sid_len);
    char *uname = uid_to_username(uid);

    for (guint j = 0; usr->fingers && j < usr->fingers->len; j++) {
      SynaDbFinger *f = &g_array_index(usr->fingers, SynaDbFinger, j);
      FpPrint *p = fp_print_new(FP_DEVICE(self));
      fpi_print_set_type(p, FPI_PRINT_RAW);
      fpi_print_set_device_stored(p, TRUE);
      fp_print_set_username(p, uname);
      fp_print_set_finger(p, syna_subtype_to_fp_finger(f->subtype));
      g_object_set(p, "fpi-data",
                   g_variant_new("(yqqq)", (guint8)1, user_dbid, f->dbid, f->subtype),
                   NULL);
      g_ptr_array_add(prints, g_object_ref_sink(p));
    }

    g_free(uname);
    syna_db_user_free(usr);
  }

  if (user_ids)
    g_array_free(user_ids, TRUE);

  g_task_return_pointer(task, prints, (GDestroyNotify)g_ptr_array_unref);
}

static void
list_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  GError *error = NULL;
  GPtrArray *prints = g_task_propagate_pointer(G_TASK(res), &error);
  fpi_device_list_complete(FP_DEVICE(source_object), prints, error);
}

static void
syna_hp_list(FpDevice *device)
{
  GTask *task = g_task_new(device, NULL, list_done, NULL);
  g_task_run_in_thread(task, list_worker);
  g_object_unref(task);
}

static void
delete_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
              GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  FpPrint *print = NULL;
  fpi_device_get_delete_data(FP_DEVICE(self), &print);
  GError *error = NULL;
  uint16_t stg_dbid = 0;
  uint16_t user_dbid = 0;
  uint16_t finger_dbid = 0;
  uint16_t subtype = syna_fp_finger_to_subtype(fp_print_get_finger(print));
  uint32_t uid = username_to_uid(fp_print_get_username(print));
  SynaDbUser *user = NULL;

  g_autoptr(GVariant) fpi_data = NULL;
  g_object_get(print, "fpi-data", &fpi_data, NULL);
  guint16 data_user_dbid = 0;
  guint16 data_subtype = 0;
  gboolean has_record_id = FALSE;
  if (fpi_data && g_variant_is_of_type(fpi_data, G_VARIANT_TYPE("(yqqq)"))) {
    guint8 ver = 0;
    g_variant_get(fpi_data, "(yqqq)", &ver, &data_user_dbid, &finger_dbid, &data_subtype);
    has_record_id = ver == 1 && data_user_dbid != 0 && finger_dbid != 0;
  }

  if (!syna_db_get_user_storage(&self->tls, "StgWindsor", &stg_dbid, NULL, &error))
    goto delete_error;
  if (stg_dbid == 0 || !syna_db_lookup_user(&self->tls, stg_dbid, uid, &user, &error))
    goto delete_error;
  if (!user) {
    g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND,
                        "No fingerprint account record exists for this Linux user");
    goto delete_error;
  }

  user_dbid = user->dbid;
  if (has_record_id) {
    if (data_user_dbid != user_dbid || data_subtype != subtype ||
        !user_has_finger_record(user, finger_dbid, subtype)) {
      g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                          "The selected fingerprint record no longer belongs to this account");
      goto delete_error;
    }
  } else if (!user_has_finger_subtype(user, subtype, &finger_dbid)) {
    g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND,
                        "The selected finger position is not enrolled for this account");
    goto delete_error;
  }
  syna_db_user_free(user);
  user = NULL;

  if (!syna_db_del_record(&self->tls, self->blobs, finger_dbid, &error))
    goto delete_error;

  SynaDbUser *remaining = NULL;
  if (!syna_db_get_user(&self->tls, user_dbid, &remaining, &error)) {
    if (!g_error_matches(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND))
      goto delete_error;
    g_clear_error(&error);
  } else if (user_has_finger_record(remaining, finger_dbid, subtype)) {
    syna_db_user_free(remaining);
    g_set_error_literal(&error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                        "The sensor still lists the fingerprint after deleting its record");
    goto delete_error;
  }
  syna_db_user_free(remaining);

  g_task_return_boolean(task, TRUE);
  return;

delete_error:
  syna_db_user_free(user);
  g_task_return_error(task, error ? error :
    g_error_new_literal(FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                        "Fingerprint removal failed without a sensor error detail"));
}

static void
delete_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  GError *error = NULL;
  g_task_propagate_boolean(G_TASK(res), &error);
  fpi_device_delete_complete(FP_DEVICE(source_object), error);
}

static void
syna_hp_delete(FpDevice *device)
{
  GTask *task = g_task_new(device, NULL, delete_done, NULL);
  g_task_run_in_thread(task, delete_worker);
  g_object_unref(task);
}

static void
clear_storage_worker(GTask *task, gpointer source_object, gpointer task_data G_GNUC_UNUSED,
                     GCancellable *cancellable G_GNUC_UNUSED)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(source_object);
  GError *error = NULL;
  uint16_t stg_dbid = 0;
  GArray *user_ids = NULL;

  if (!syna_db_get_user_storage(&self->tls, "StgWindsor", &stg_dbid, &user_ids, &error)) {
    if (g_error_matches(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND)) {
      g_clear_error(&error);
      g_task_return_boolean(task, TRUE);
      return;
    }
    g_task_return_error(task, error);
    return;
  }

  for (guint i = 0; user_ids && i < user_ids->len; i++) {
    uint16_t user_dbid = g_array_index(user_ids, uint16_t, i);
    SynaDbUser *usr = NULL;
    if (!syna_db_get_user(&self->tls, user_dbid, &usr, &error)) {
      if (g_error_matches(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND)) {
        g_clear_error(&error);
        continue;
      }
      goto clear_storage_error;
    }
    if (!usr)
      continue;
    for (guint j = 0; usr->fingers && j < usr->fingers->len; j++) {
      SynaDbFinger *f = &g_array_index(usr->fingers, SynaDbFinger, j);
      if (!syna_db_del_record(&self->tls, self->blobs, f->dbid, &error)) {
        if (g_error_matches(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_NOT_FOUND)) {
          g_clear_error(&error);
          continue;
        }
        syna_db_user_free(usr);
        goto clear_storage_error;
      }
    }
    /* Keep user metadata rows after deleting their fingers. Synaptics marks
     * deleted rows as historical objects; dropping the tiny empty user row
     * creates more unreclaimable history without returning flash capacity. */
    syna_db_user_free(usr);
  }

  if (user_ids)
    g_array_free(user_ids, TRUE);

  g_task_return_boolean(task, TRUE);
  return;

clear_storage_error:
  if (user_ids)
    g_array_free(user_ids, TRUE);
  g_task_return_error(task, error ? error :
    g_error_new_literal(FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL,
                        "Clearing fingerprint storage failed without a sensor error detail"));
}

static void
clear_storage_done(GObject *source_object, GAsyncResult *res, gpointer user_data G_GNUC_UNUSED)
{
  GError *error = NULL;
  g_task_propagate_boolean(G_TASK(res), &error);
  fpi_device_clear_storage_complete(FP_DEVICE(source_object), error);
}

static void
syna_hp_clear_storage(FpDevice *device)
{
  GTask *task = g_task_new(device, NULL, clear_storage_done, NULL);
  g_task_run_in_thread(task, clear_storage_worker);
  g_object_unref(task);
}

/* -------------------- GOBJECT BOILERPLATE -------------------- */

static void
fpi_device_syna_hp_init(FpiDeviceSynaHp *self)
{
  (void)self;
}

static void
fpi_device_syna_hp_finalize(GObject *object)
{
  FpiDeviceSynaHp *self = FPI_DEVICE_SYNA_HP(object);
  cleanup_session(self);
  syna_hp_unbind_cancellable(self);
  G_OBJECT_CLASS(fpi_device_syna_hp_parent_class)->finalize(object);
}

static void
fpi_device_syna_hp_class_init(FpiDeviceSynaHpClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS(klass);
  FpDeviceClass *dev_class = FP_DEVICE_CLASS(klass);

  obj_class->finalize = fpi_device_syna_hp_finalize;

  dev_class->id = FP_COMPONENT;
  dev_class->full_name = "Synaptics Validity / FS7600 HP Fingerprint Sensor";
  dev_class->type = FP_DEVICE_TYPE_USB;
  dev_class->id_table = syna_hp_id_table;
  dev_class->scan_type = FP_SCAN_TYPE_PRESS;
  dev_class->nr_enroll_stages = 8;
  dev_class->temp_hot_seconds = -1;

  dev_class->usb_discover = syna_hp_usb_discover;
  dev_class->probe = syna_hp_probe;
  dev_class->open = syna_hp_open;
  dev_class->close = syna_hp_close;
  dev_class->enroll = syna_hp_enroll;
  dev_class->verify = syna_hp_verify;
  dev_class->identify = syna_hp_identify;
  dev_class->list = syna_hp_list;
  dev_class->delete = syna_hp_delete;
  dev_class->clear_storage = syna_hp_clear_storage;
  dev_class->cancel = syna_hp_cancel;

  fpi_device_class_auto_initialize_features(dev_class);
}

G_MODULE_EXPORT const gchar *
g_module_check_init(GModule *module)
{
  g_module_make_resident(module);
  return NULL;
}

G_MODULE_EXPORT GType
fpi_tod_shared_driver_get_type(void)
{
  return fpi_device_syna_hp_get_type();
}
