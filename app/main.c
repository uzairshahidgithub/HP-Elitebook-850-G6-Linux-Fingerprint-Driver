#define ADW_DISABLE_DEPRECATION_WARNINGS
#include <adwaita.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gusb.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define APP_ID "com.uzairshahid.FingerprintDriverHardware"
#define AUTH_ACTION "com.uzairshahid.FingerprintDriverHardware.access"
#define FPRINT_NAME "net.reactivated.Fprint"
#define FPRINT_MANAGER_PATH "/net/reactivated/Fprint/Manager"
#define FPRINT_MANAGER_IFACE "net.reactivated.Fprint.Manager"
#define FPRINT_DEVICE_IFACE "net.reactivated.Fprint.Device"
#define DBUS_PROPERTIES_IFACE "org.freedesktop.DBus.Properties"

typedef struct {
  GtkApplication *application;
  GtkWidget *window;
  GtkWidget *toast_overlay;
  GtkWidget *access_button;
  GtkWidget *refresh_button;
  GtkWidget *device_title;
  GtkWidget *health_label;
  GtkWidget *detail_label;
  GtkWidget *enroll_button;
  GtkWidget *cancel_button;
  GtkWidget *remove_all_button;
  GtkWidget *finger_drop_down;
  GtkWidget *progress;
  GtkWidget *enroll_label;
  GtkWidget *prints_box;
  GtkWidget *busy_spinner;
  GtkWidget *fingerprint_diagram;
  GtkWidget *finger_presence_label;
  GtkWidget *metrics_label;
  gchar **prints_cache;
  guint diagram_stages;
  guint diagram_total;
  gboolean diagram_finger_present;
  gboolean authenticated;
  gboolean auth_pending;
  gboolean prints_loaded;
  gboolean prints_current;
  gboolean device_ready;
  guint operation_generation;
  gchar *device_path;
  GCancellable *operation_cancel;
  gboolean busy;
} AppState;

typedef struct {
  gchar *device_path;
  gchar *device_name;
  gchar *scan_type;
  gchar **prints;
  gchar *health_message;
  gchar *prints_message;
  gint stages;
  gboolean prints_loaded;
  gboolean device_ready;
} HealthResult;

typedef struct {
  AppState *app;
  gchar *device_path;
  gchar *finger;
  gboolean ok;
  gchar *message;
  gchar **prints;
  guint kind;
  guint stages_passed;
  guint stages_total;
  guint retries;
  gchar *metric_outcome;
} OperationResult;

typedef enum {
  OP_ENROLL,
  OP_VERIFY,
  OP_DELETE,
  OP_DELETE_ALL,
} OperationKind;

static const gchar *
delete_method(OperationKind kind)
{
  return kind == OP_DELETE ? "DeleteEnrolledFinger" : "DeleteEnrolledFingers";
}

typedef struct {
  OperationKind kind;
  AppState *app;
  gchar *device_path;
  gchar *finger;
  GCancellable *cancel;
  guint generation;
} Operation;

typedef struct {
  GMainLoop *loop;
  GMainContext *context;
  AppState *app;
  gboolean done;
  gboolean success;
  guint stage;
  guint stages;
  gint64 started_us;
  guint retries;
  gchar *message;
  gchar *terminal_status;
  gboolean enrolling;
  gboolean finger_present;
  guint generation;
} SignalWait;

typedef struct {
  AppState *app;
  gchar *message;
  gdouble fraction;
  guint stages_passed;
  guint stages_total;
  gboolean finger_present;
  guint generation;
} UiUpdate;

typedef struct {
  AppState *app;
  guint stages_passed;
  guint stages_total;
  gboolean finger_present;
  guint generation;
} DiagramUpdate;

static void set_label(GtkWidget *widget, const gchar *text);

#define METRICS_DIR "fingerprint-driver-hardware"
#define METRICS_FILE "quality-metrics.tsv"

static gchar *
metrics_path(void)
{
  return g_build_filename(g_get_user_state_dir(), METRICS_DIR, METRICS_FILE, NULL);
}

static guint
metrics_count(void)
{
  g_autofree gchar *path = metrics_path();
  g_autofree gchar *contents = NULL;
  gsize length = 0;
  if (!g_file_get_contents(path, &contents, &length, NULL) || length == 0)
    return 0;
  guint lines = 0;
  for (gsize i = 0; i < length; i++)
    lines += contents[i] == '\n';
  return lines > 0 ? lines - 1 : 0;
}

static void
update_metrics_label(AppState *app)
{
  if (!app || !app->metrics_label)
    return;
  g_autofree gchar *path = metrics_path();
  g_autofree gchar *message = g_strdup_printf("%u local operation records · %s",
                                                metrics_count(), path);
  set_label(app->metrics_label, message);
}

static gboolean
refresh_metrics_label(gpointer user_data)
{
  update_metrics_label(user_data);
  return G_SOURCE_REMOVE;
}

static void
record_metric(AppState *app, const gchar *action, gint64 duration_us, guint stages_passed,
              guint stages_total, guint retries, const gchar *outcome)
{
  g_autofree gchar *path = metrics_path();
  g_autofree gchar *directory = g_path_get_dirname(path);
  if (g_mkdir_with_parents(directory, 0700) != 0)
    return;
  (void)chmod(directory, 0700);
  int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0)
    return;
  (void)fchmod(fd, 0600);
  if (flock(fd, LOCK_EX) != 0) {
    close(fd);
    return;
  }
  struct stat st;
  if (fstat(fd, &st) == 0 && st.st_size == 0) {
    static const gchar header[] = "timestamp_utc\taction\tduration_ms\taccepted_stages\ttotal_stages\tretries\toutcome\n";
    ssize_t header_bytes = write(fd, header, sizeof(header) - 1);
    (void)header_bytes;
  }
  g_autoptr(GDateTime) now = g_date_time_new_now_utc();
  g_autofree gchar *timestamp = g_date_time_format_iso8601(now);
  g_autofree gchar *line = g_strdup_printf("%s\t%s\t%" G_GINT64_FORMAT "\t%u\t%u\t%u\t%s\n",
                                            timestamp ? timestamp : "unknown",
                                            action,
                                            MAX((gint64)0, duration_us / 1000),
                                            stages_passed, stages_total, retries, outcome);
  gsize remaining = strlen(line);
  const gchar *cursor = line;
  while (remaining > 0) {
    ssize_t written = write(fd, cursor, remaining);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      break;
    cursor += written;
    remaining -= (gsize)written;
  }
  (void)flock(fd, LOCK_UN);
  close(fd);
  g_idle_add(refresh_metrics_label, app);
}

static gboolean
has_enrolled_finger(gchar **prints, const gchar *finger)
{
  if (!prints || !finger)
    return FALSE;
  for (guint i = 0; prints[i]; i++)
    if (g_str_equal(prints[i], finger))
      return TRUE;
  return FALSE;
}

static gboolean
finger_slot_available(gchar **prints, const gchar *finger)
{
  return finger && !has_enrolled_finger(prints, finger);
}

static const gchar *finger_names[] = {
  "left-thumb", "left-index-finger", "left-middle-finger", "left-ring-finger",
  "left-little-finger", "right-thumb", "right-index-finger", "right-middle-finger",
  "right-ring-finger", "right-little-finger", NULL
};

static void
set_label(GtkWidget *widget, const gchar *text)
{
  gtk_label_set_text(GTK_LABEL(widget), text ? text : "");
}

static void
health_result_free(HealthResult *result)
{
  if (!result)
    return;
  g_free(result->device_path);
  g_free(result->device_name);
  g_free(result->scan_type);
  g_strfreev(result->prints);
  g_free(result->health_message);
  g_free(result->prints_message);
  g_free(result);
}

static void
operation_free(Operation *op)
{
  if (!op)
    return;
  g_free(op->device_path);
  g_free(op->finger);
  g_clear_object(&op->cancel);
  g_free(op);
}

static gboolean error_is_no_enrolled_prints(GError *error);

static const gchar *
verify_metric_outcome(const gchar *status, gboolean cancelled)
{
  if (cancelled)
    return "cancelled";
  if (g_strcmp0(status, "verify-match") == 0)
    return "match";
  if (g_strcmp0(status, "verify-no-match") == 0)
    return "no-match";
  return "technical-failure";
}

static gchar *
error_message(GError *error)
{
  if (!error)
    return g_strdup("The fingerprint service returned an unknown error.");
  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return g_strdup("Operation cancelled.");
  g_autofree gchar *remote_name = g_dbus_error_get_remote_error(error);
  if ((remote_name && g_str_has_suffix(remote_name, ".AlreadyInUse")) ||
      g_strrstr(error->message, "AlreadyInUse"))
    return g_strdup("The reader is busy. Close other fingerprint tools and try again.");
  g_autofree gchar *lower_message = g_ascii_strdown(error->message, -1);
  if (strstr(lower_message, "database full") || strstr(lower_message, "storage full"))
    return g_strdup_printf("The reader's shared fingerprint database is full. %s The driver checks whether the entire live sensor database is empty and can reclaim deleted history only in that case. If enrolled or unrecognized records remain, it preserves them because erasing this shared database would remove fingerprints for every Linux account.",
                           error->message);
  if (strstr(lower_message, "already in use") || strstr(lower_message, "device is busy"))
    return g_strdup("The reader is busy. Close other fingerprint tools and try again.");
  if ((remote_name && g_str_has_suffix(remote_name, ".NoSuchDevice")) ||
      g_strrstr(error->message, "NoSuchDevice") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT))
    return g_strdup("The reader is no longer available. Scan again to reconnect.");
  if ((remote_name && (g_str_has_suffix(remote_name, ".PermissionDenied") ||
                       g_str_has_suffix(remote_name, ".AccessDenied"))) ||
      g_strrstr(error->message, "PermissionDenied") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_AUTH_FAILED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
    return g_strdup("The fingerprint operation was denied by system policy. Check PolicyKit and your user permissions.");
  if (error_is_no_enrolled_prints(error))
    return g_strdup("No fingerprints are enrolled for this Linux account.");
  if (remote_name && (g_str_has_suffix(remote_name, ".Duplicate") ||
                      g_str_has_suffix(remote_name, ".AlreadyExists") ||
                      g_str_has_suffix(remote_name, ".DataDuplicate")))
    return g_strdup("This finger is already enrolled. Choose another finger or remove the old entry.");
  if (strstr(lower_message, "already matches a fingerprint stored") ||
      strstr(lower_message, "already matches a saved fingerprint"))
    return g_strdup("This finger matches a print already saved on the reader. Remove its existing enrollment from the Linux account that owns it, or choose a different finger.");
  if ((remote_name && (g_str_has_suffix(remote_name, ".ServiceUnknown") ||
                       g_str_has_suffix(remote_name, ".NameHasNoOwner"))) ||
      g_strrstr(error->message, "ServiceUnknown") ||
      g_strrstr(error->message, "NameHasNoOwner") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER))
    return g_strdup("fprintd is not available on the system bus. It will reconnect on the next check; verify that fprintd is installed and running.");
  if ((strstr(lower_message, "could not connect") ||
       strstr(lower_message, "connection refused") ||
       strstr(lower_message, "failed to connect to system bus")) &&
      error->domain == G_IO_ERROR)
    return g_strdup("The system D-Bus is not reachable. Check that the system bus is running, then run the reader health check again.");
  if ((remote_name && g_str_has_suffix(remote_name, ".NotSupported")) ||
      g_strrstr(error->message, "NotSupported"))
    return g_strdup("This reader is detected, but its capture protocol is not supported yet.");
  if ((remote_name && (g_str_has_suffix(remote_name, ".NoReply") ||
                       g_str_has_suffix(remote_name, ".Timeout") ||
                       g_str_has_suffix(remote_name, ".TimedOut"))) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
    return g_strdup("fprintd did not answer in time. The operation was stopped; wait briefly, then run the reader health check again.");
  if ((remote_name && (g_str_has_suffix(remote_name, ".Disconnected") ||
                       g_str_has_suffix(remote_name, ".ConnectionClosed"))) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_DISCONNECTED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CLOSED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_BROKEN_PIPE))
    return g_strdup("The system D-Bus connection closed. The app will reconnect on the next action; run the reader health check again.");
  if ((remote_name && (g_str_has_suffix(remote_name, ".UnknownMethod") ||
                       g_str_has_suffix(remote_name, ".InvalidArgs"))) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS))
    return g_strdup("The fingerprint service rejected an expected request. Check that fprintd and the bundled driver package are compatible and up to date.");
  if (remote_name) {
    g_dbus_error_strip_remote_error(error);
    return g_strdup_printf("The fingerprint service returned D-Bus error %s: %s. Run a reader health check and include this detail if the error repeats.",
                            remote_name, error->message);
  }
  return g_strdup(error->message);
}

static gboolean
error_is_no_enrolled_prints(GError *error)
{
  if (!error)
    return FALSE;
  g_autofree gchar *remote_name = g_dbus_error_get_remote_error(error);
  return (remote_name && g_str_has_suffix(remote_name, ".NoEnrolledPrints")) ||
         g_strrstr(error->message, "NoEnrolledPrints") != NULL;
}

static GDBusConnection *
connect_system_bus(GCancellable *cancel, GError **error)
{
  g_autofree gchar *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, cancel, error);
  if (!address)
    return NULL;
  GDBusConnection *bus = g_dbus_connection_new_for_address_sync(
    address,
    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
      G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
    NULL, cancel, error);
  if (bus)
    g_dbus_connection_set_exit_on_close(bus, FALSE);
  return bus;
}

static void
close_system_bus(GDBusConnection *bus)
{
  if (bus && !g_dbus_connection_is_closed(bus)) {
    gboolean closed = g_dbus_connection_close_sync(bus, NULL, NULL);
    (void)closed;
  }
}

static void
combine_cleanup_error(GError **primary, GError *cleanup, const gchar *context)
{
  if (!cleanup)
    return;
  g_autofree gchar *cleanup_text = error_message(cleanup);
  if (*primary) {
    g_autofree gchar *primary_text = error_message(*primary);
    g_clear_error(primary);
    g_set_error(primary, G_IO_ERROR, G_IO_ERROR_FAILED,
                "%s %s: %s", primary_text, context, cleanup_text);
  } else {
    g_set_error(primary, G_IO_ERROR, G_IO_ERROR_FAILED,
                "%s: %s", context, cleanup_text);
  }
  g_error_free(cleanup);
}

static GVariant *
call_sync(GDBusConnection *bus, const gchar *path, const gchar *iface,
          const gchar *method, GVariant *params, GCancellable *cancel, GError **error)
{
  return g_dbus_connection_call_sync(bus, FPRINT_NAME, path, iface, method, params,
                                     NULL, G_DBUS_CALL_FLAGS_NONE, 30000, cancel, error);
}

static gboolean
call_discard_sync(GDBusConnection *bus, const gchar *path, const gchar *iface,
                  const gchar *method, GVariant *params, GCancellable *cancel,
                  GError **error)
{
  GVariant *reply = call_sync(bus, path, iface, method, params, cancel, error);
  if (!reply)
    return FALSE;
  g_variant_unref(reply);
  return TRUE;
}

static gchar **
list_prints(GDBusConnection *bus, const gchar *path, GCancellable *cancel, GError **error)
{
  GVariant *reply = call_sync(bus, path, FPRINT_DEVICE_IFACE, "ListEnrolledFingers",
                              g_variant_new("(s)", ""), cancel, error);
  if (!reply)
    return NULL;
  gchar **prints = NULL;
  g_variant_get(reply, "(^as)", &prints);
  g_variant_unref(reply);
  return prints;
}

static gchar *
scan_usb_reader(GCancellable *cancel)
{
  static const guint16 supported[][2] = {
    { 0x06cb, 0x00b7 }, { 0x06cb, 0x009a }, { 0x06cb, 0x00c0 }, { 0x06cb, 0x00d8 },
    { 0x06cb, 0x00c4 }, { 0x06cb, 0x00df }, { 0x06cb, 0x00e9 }, { 0x06cb, 0x00f0 },
    { 0x06cb, 0x0103 }, { 0x06cb, 0x0104 }, { 0x06cb, 0x0106 },
    { 0x138a, 0x0090 }, { 0x138a, 0x0097 }, { 0x138a, 0x009d }, { 0x138a, 0x00ab },
  };
  g_autoptr(GError) error = NULL;
  g_autoptr(GUsbContext) context = g_usb_context_new(&error);
  if (!context)
    return g_strdup("USB scan unavailable; check fprintd and device permissions.");
  g_usb_context_enumerate(context);
  GPtrArray *devices = g_usb_context_get_devices(context);
  gchar *found = NULL;
  for (guint i = 0; devices && i < devices->len && !found; i++) {
    GUsbDevice *device = g_ptr_array_index(devices, i);
    guint16 vid = g_usb_device_get_vid(device);
    guint16 pid = g_usb_device_get_pid(device);
    for (guint j = 0; j < G_N_ELEMENTS(supported); j++) {
      if (vid == supported[j][0] && pid == supported[j][1]) {
        found = g_strdup_printf("USB reader %04X:%04X is present, but fprintd did not expose it. Check the installed TOD module and service logs.", vid, pid);
        break;
      }
    }
  }
  if (devices)
    g_ptr_array_unref(devices);
  if (cancel && g_cancellable_is_cancelled(cancel)) {
    g_free(found);
    return g_strdup("Hardware check cancelled.");
  }
  return found ? found : g_strdup("No supported Synaptics reader was found on USB or through fprintd.");
}

static GVariant *
get_device_properties(GDBusConnection *bus, const gchar *path,
                     GCancellable *cancel, GError **error)
{
  return g_dbus_connection_call_sync(bus, FPRINT_NAME, path, DBUS_PROPERTIES_IFACE,
                                     "GetAll", g_variant_new("(s)", FPRINT_DEVICE_IFACE),
                                     G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
                                     15000, cancel, error);
}

static void
health_worker(GTask *task, gpointer source G_GNUC_UNUSED,
              gpointer task_data G_GNUC_UNUSED, GCancellable *cancel)
{
  AppState *app = g_task_get_task_data(task);
  gint64 started_us = g_get_monotonic_time();
  g_autoptr(GError) error = NULL;
  g_autoptr(GDBusConnection) bus = connect_system_bus(cancel, &error);
  if (!bus) {
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0, 0, 0,
                  cancel && g_cancellable_is_cancelled(cancel) ? "cancelled" : "failure");
    g_task_return_error(task, g_steal_pointer(&error));
    return;
  }

  g_autoptr(GVariant) reply = call_sync(bus, FPRINT_MANAGER_PATH, FPRINT_MANAGER_IFACE,
                                        "GetDevices", NULL, cancel, &error);
  if (!reply) {
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0, 0, 0,
                  cancel && g_cancellable_is_cancelled(cancel) ? "cancelled" : "failure");
    close_system_bus(bus);
    g_task_return_error(task, g_steal_pointer(&error));
    return;
  }
  GVariant *paths = g_variant_get_child_value(reply, 0);
  if (g_variant_n_children(paths) == 0) {
    g_variant_unref(paths);
    g_autofree gchar *diagnostic = scan_usb_reader(cancel);
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0, 0, 0, "failure");
    close_system_bus(bus);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s", diagnostic);
    return;
  }

  HealthResult *result = g_new0(HealthResult, 1);
  GVariant *first_path = g_variant_get_child_value(paths, 0);
  result->device_path = g_strdup(g_variant_get_string(first_path, NULL));
  g_variant_unref(first_path);
  g_variant_unref(paths);

  /* Listing belongs to the signed-in D-Bus caller and does not need the
   * reader to be opened. Do it first so a busy or broken sensor cannot hide
   * fingerprints that fprintd can still report. */
  result->prints = list_prints(bus, result->device_path, cancel, &error);
  if (error_is_no_enrolled_prints(error)) {
    g_clear_error(&error);
    result->prints = g_new0(gchar *, 1);
    result->prints_loaded = TRUE;
  } else if (error) {
    result->prints_message = error_message(error);
    g_clear_error(&error);
  } else {
    result->prints_loaded = TRUE;
  }

  g_autoptr(GVariant) props_reply = get_device_properties(bus, result->device_path, cancel, &error);
  if (!props_reply) {
    result->health_message = error_message(error);
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0,
                  result->stages > 0 ? result->stages : 0, 0, "failure");
    close_system_bus(bus);
    g_task_return_pointer(task, result, (GDestroyNotify)health_result_free);
    return;
  }
  GVariant *props = g_variant_get_child_value(props_reply, 0);
  GVariant *value = g_variant_lookup_value(props, "name", G_VARIANT_TYPE_STRING);
  result->device_name = value ? g_variant_dup_string(value, NULL) : g_strdup("Fingerprint reader");
  g_clear_pointer(&value, g_variant_unref);
  value = g_variant_lookup_value(props, "scan-type", G_VARIANT_TYPE_STRING);
  result->scan_type = value ? g_variant_dup_string(value, NULL) : g_strdup("unknown");
  g_clear_pointer(&value, g_variant_unref);
  value = g_variant_lookup_value(props, "num-enroll-stages", G_VARIANT_TYPE_INT32);
  result->stages = value ? g_variant_get_int32(value) : -1;
  g_clear_pointer(&value, g_variant_unref);
  g_variant_unref(props);

  if (!call_discard_sync(bus, result->device_path, FPRINT_DEVICE_IFACE, "Claim",
                         g_variant_new("(s)", ""), cancel, &error)) {
    result->health_message = error_message(error);
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0,
                  result->stages > 0 ? result->stages : 0, 0, "failure");
    close_system_bus(bus);
    g_task_return_pointer(task, result, (GDestroyNotify)health_result_free);
    return;
  }

  g_autoptr(GVariant) claimed_props_reply = get_device_properties(bus, result->device_path, cancel, NULL);
  if (claimed_props_reply) {
    GVariant *claimed_props = g_variant_get_child_value(claimed_props_reply, 0);
    GVariant *claimed_stages = g_variant_lookup_value(claimed_props, "num-enroll-stages", G_VARIANT_TYPE_INT32);
    if (claimed_stages) {
      result->stages = g_variant_get_int32(claimed_stages);
      g_variant_unref(claimed_stages);
    }
    g_variant_unref(claimed_props);
  }

  if (!call_discard_sync(bus, result->device_path, FPRINT_DEVICE_IFACE, "Release", NULL, NULL, &error)) {
    result->health_message = error_message(error);
    record_metric(app, "health", g_get_monotonic_time() - started_us, 0,
                  result->stages > 0 ? result->stages : 0, 0, "failure");
    close_system_bus(bus);
    g_task_return_pointer(task, result, (GDestroyNotify)health_result_free);
    return;
  }
  result->device_ready = TRUE;
  result->health_message = g_strdup("Device opened and released successfully.");
  record_metric(app, "health", g_get_monotonic_time() - started_us, 0,
                result->stages > 0 ? result->stages : 0, 0, "success");
  close_system_bus(bus);
  g_task_return_pointer(task, result, (GDestroyNotify)health_result_free);
}

static const gchar *
status_text(const gchar *status, gboolean enrolling)
{
  if (g_str_equal(status, "enroll-stage-passed")) return "Good scan. Lift your finger, then place it again when prompted.";
  if (g_str_equal(status, "enroll-retry-scan") || g_str_equal(status, "verify-retry-scan")) return "Try again with your finger flat on the reader.";
  if (g_str_equal(status, "enroll-finger-not-centered") || g_str_equal(status, "verify-finger-not-centered")) return "Move your finger to the center of the sensor.";
  if (g_str_equal(status, "enroll-remove-and-retry") || g_str_equal(status, "verify-remove-and-retry")) return "Lift your finger completely, then try again.";
  if (g_str_equal(status, "enroll-too-fast") || g_str_equal(status, "verify-too-fast")) return "Keep your finger still until the reader asks you to lift it.";
  if (g_str_equal(status, "enroll-swipe-too-short") || g_str_equal(status, "verify-swipe-too-short")) return "Move your finger slowly across the sensor.";
  if (g_str_equal(status, "enroll-duplicate")) return "This finger is already enrolled. Choose another finger or remove the old entry.";
  if (g_str_equal(status, "enroll-data-full")) return "The reader's shared fingerprint database is full. Deleted sensor records may still occupy flash. Do not keep retrying; review the fprintd storage inventory before enrollment.";
  if (g_str_equal(status, "verify-match")) return "Fingerprint verified.";
  if (g_str_equal(status, "verify-no-match")) return "No match. Try again, or enroll this finger again.";
  if (g_str_equal(status, "enroll-completed")) return "Fingerprint saved for your current Linux account.";
  if (g_str_equal(status, "enroll-failed")) return "Enrollment failed. Clean the sensor and try again.";
  if (g_str_equal(status, "enroll-disconnected") || g_str_equal(status, "verify-disconnected")) return "Reader disconnected. Reconnect it and run a health check.";
  if (g_str_equal(status, "enroll-unknown-error") || g_str_equal(status, "verify-unknown-error")) return "The service reported a sensor error. Review fprintd logs before retrying.";
  return enrolling ? "Follow the reader prompts. Use one finger for every scan." : "Place the enrolled finger on the reader.";
}

static gchar *
enroll_stage_guidance(guint accepted, guint total)
{
  static const gchar *directions[] = {
    "slightly toward the fingertip",
    "slightly toward the palm",
    "slightly toward the left edge",
    "slightly toward the right edge",
    "with a small clockwise turn",
    "with a small counterclockwise turn",
    "back at the center",
    "slightly toward the upper-left edge",
    "slightly toward the upper-right edge",
    "slightly toward the lower-left edge",
    "slightly toward the lower-right edge",
  };
  if (total == 0)
    return g_strdup("Good scan. Lift your finger completely, then follow the next reader prompt.");
  const guint direction_index = accepted > 0 ? (accepted - 1) % G_N_ELEMENTS(directions) : 0;
  const gchar *direction = directions[direction_index];
  return g_strdup_printf("Good scan · %u of %u accepted. Lift fully, then place the same finger %s with light, steady contact.",
                         accepted, total, direction);
}

static gboolean
status_is_retry(const gchar *status)
{
  return g_str_has_suffix(status, "retry-scan") ||
         g_str_has_suffix(status, "finger-not-centered") ||
         g_str_has_suffix(status, "remove-and-retry") ||
         g_str_has_suffix(status, "too-fast") ||
         g_str_has_suffix(status, "swipe-too-short");
}

static void
draw_fingerprint_ridge(cairo_t *cr, guint index)
{
  const gdouble inset = index * 4.6;
  const gdouble top = 23.0 + index * 3.0;
  cairo_move_to(cr, 30.0 + inset * 0.35, 143.0 - index * 1.7);
  cairo_curve_to(cr, 17.0 + inset, 68.0 - index * 3.0,
                 42.0 + inset * 0.55, top, 90.0, top);
  cairo_curve_to(cr, 138.0 - inset * 0.55, top,
                 163.0 - inset, 68.0 - index * 3.0,
                 150.0 - inset * 0.35, 143.0 - index * 1.7);
}

static void
draw_fingerprint(GtkDrawingArea *area G_GNUC_UNUSED, cairo_t *cr,
                 int width, int height, gpointer user_data)
{
  AppState *app = user_data;
  const guint ridges = 9;
  const gdouble scale = MIN(width / 180.0, height / 180.0);
  cairo_save(cr);
  cairo_translate(cr, (width - 180 * scale) / 2.0, (height - 180 * scale) / 2.0);
  cairo_scale(cr, scale, scale);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  for (guint i = 0; i < ridges; i++) {
    guint stage_for_ridge = app->diagram_total > 0
      ? (i * app->diagram_total) / ridges : i;
    gboolean accepted = app->diagram_stages > 0 && stage_for_ridge < app->diagram_stages;
    cairo_set_line_width(cr, 7.0);
    cairo_set_source_rgba(cr, 0.04, 0.07, 0.10, 0.55);
    draw_fingerprint_ridge(cr, i);
    cairo_stroke(cr);
    cairo_set_line_width(cr, 4.0);
    if (accepted || app->diagram_finger_present)
      cairo_set_source_rgba(cr, 0.30, 0.88, 0.54, 0.98);
    else
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.88);
    draw_fingerprint_ridge(cr, i);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

static gboolean
update_operation_ui(gpointer data)
{
  UiUpdate *update = data;
  if (update->app && update->app->enroll_label &&
      update->generation == update->app->operation_generation) {
    set_label(update->app->enroll_label, update->message);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(update->app->progress), update->fraction);
    update->app->diagram_stages = update->stages_passed;
    update->app->diagram_total = update->stages_total;
    update->app->diagram_finger_present = update->finger_present;
    if (update->app->finger_presence_label)
      set_label(update->app->finger_presence_label, update->finger_present
        ? "Sensor detects your finger · hold it in place."
        : "Waiting for the next scan · accepted scan marks stay green.");
    gtk_widget_queue_draw(update->app->fingerprint_diagram);
  }
  g_free(update->message);
  g_free(update);
  return G_SOURCE_REMOVE;
}

static void
queue_operation_message(AppState *app, const gchar *message, gdouble fraction,
                        guint stages_passed, guint stages_total,
                        gboolean finger_present, guint generation)
{
  UiUpdate *update = g_new0(UiUpdate, 1);
  update->app = app;
  update->message = g_strdup(message);
  update->fraction = fraction;
  update->stages_passed = stages_passed;
  update->stages_total = stages_total;
  update->finger_present = finger_present;
  update->generation = generation;
  g_idle_add(update_operation_ui, update);
}

static gboolean
update_diagram_ui(gpointer data)
{
  DiagramUpdate *update = data;
  if (update->app && update->app->fingerprint_diagram &&
      update->generation == update->app->operation_generation) {
    update->app->diagram_stages = update->stages_passed;
    update->app->diagram_total = update->stages_total;
    update->app->diagram_finger_present = update->finger_present;
    if (update->app->finger_presence_label)
      set_label(update->app->finger_presence_label, update->finger_present
        ? "Sensor detects your finger · hold it in place."
        : "Waiting for the next scan · accepted scan marks stay green.");
    gtk_widget_queue_draw(update->app->fingerprint_diagram);
  }
  g_free(update);
  return G_SOURCE_REMOVE;
}

static void
queue_diagram_update(AppState *app, guint stages_passed, guint stages_total,
                     gboolean finger_present, guint generation)
{
  DiagramUpdate *update = g_new0(DiagramUpdate, 1);
  update->app = app;
  update->stages_passed = stages_passed;
  update->stages_total = stages_total;
  update->finger_present = finger_present;
  update->generation = generation;
  g_idle_add(update_diagram_ui, update);
}

static void
status_signal(GDBusConnection *connection G_GNUC_UNUSED, const gchar *sender G_GNUC_UNUSED,
              const gchar *path G_GNUC_UNUSED, const gchar *iface G_GNUC_UNUSED,
              const gchar *signal, GVariant *params, gpointer user_data)
{
  SignalWait *wait = user_data;
  if ((wait->enrolling && !g_str_equal(signal, "EnrollStatus")) ||
      (!wait->enrolling && !g_str_equal(signal, "VerifyStatus")))
    return;

  const gchar *status;
  gboolean done;
  g_variant_get(params, "(&sb)", &status, &done);
  g_free(wait->message);
  wait->message = g_strdup(status_text(status, wait->enrolling));
  if (g_str_equal(status, "enroll-stage-passed")) {
    wait->stage++;
    g_free(wait->message);
    wait->message = enroll_stage_guidance(wait->stage, wait->stages);
  } else if (status_is_retry(status)) {
    wait->retries++;
  }
  queue_operation_message(wait->app, wait->message,
                          wait->enrolling && wait->stages > 0
                            ? MIN(0.95, (gdouble)wait->stage / wait->stages) : 0.0,
                          wait->stage, wait->stages, wait->finger_present,
                          wait->generation);
  if (done) {
    wait->done = TRUE;
    g_free(wait->terminal_status);
    wait->terminal_status = g_strdup(status);
    wait->success = wait->enrolling ? g_str_equal(status, "enroll-completed") : g_str_equal(status, "verify-match");
    g_main_loop_quit(wait->loop);
  }
}

static gboolean
lookup_boolean_property(GVariant *properties, const gchar *name, gboolean *value)
{
  g_autoptr(GVariant) property = g_variant_lookup_value(properties, name, G_VARIANT_TYPE_BOOLEAN);
  if (!property)
    return FALSE;
  *value = g_variant_get_boolean(property);
  return TRUE;
}

static gboolean
strv_variant_contains(GVariant *values, const gchar *target)
{
  GVariantIter iter;
  const gchar *value;
  g_variant_iter_init(&iter, values);
  while (g_variant_iter_next(&iter, "&s", &value))
    if (g_str_equal(value, target))
      return TRUE;
  return FALSE;
}

static void
device_properties_changed(GDBusConnection *connection G_GNUC_UNUSED,
                          const gchar *sender G_GNUC_UNUSED,
                          const gchar *path G_GNUC_UNUSED,
                          const gchar *iface G_GNUC_UNUSED,
                          const gchar *signal G_GNUC_UNUSED,
                          GVariant *params, gpointer user_data)
{
  SignalWait *wait = user_data;
  const gchar *changed_interface;
  g_autoptr(GVariant) changed = NULL;
  g_autoptr(GVariant) invalidated = NULL;
  g_variant_get(params, "(&s@a{sv}@as)", &changed_interface, &changed, &invalidated);
  if (!g_str_equal(changed_interface, FPRINT_DEVICE_IFACE))
    return;

  gboolean present;
  gboolean should_update = lookup_boolean_property(changed, "finger-present", &present);
  if (should_update) {
    wait->finger_present = present;
  } else if (strv_variant_contains(invalidated, "finger-present")) {
    wait->finger_present = FALSE;
    should_update = TRUE;
  }
  if (should_update)
    queue_diagram_update(wait->app, wait->stage, wait->stages,
                         wait->finger_present, wait->generation);
}

static gboolean
cancel_poll(gpointer user_data)
{
  struct { SignalWait *wait; GCancellable *cancel; } *poll = user_data;
  if (g_cancellable_is_cancelled(poll->cancel)) {
    poll->wait->done = TRUE;
    poll->wait->success = FALSE;
    g_free(poll->wait->message);
    poll->wait->message = g_strdup("Operation cancelled.");
    queue_operation_message(poll->wait->app, poll->wait->message, 0.0,
                            poll->wait->stage, poll->wait->stages,
                            poll->wait->finger_present, poll->wait->generation);
    g_main_loop_quit(poll->wait->loop);
    return G_SOURCE_REMOVE;
  }
  if (g_get_monotonic_time() - poll->wait->started_us > 5 * 60 * G_USEC_PER_SEC) {
    poll->wait->done = TRUE;
    poll->wait->success = FALSE;
    g_free(poll->wait->message);
    poll->wait->message = g_strdup("The reader stopped responding. The operation timed out; run a health check before retrying.");
    queue_operation_message(poll->wait->app, poll->wait->message, 0.0,
                            poll->wait->stage, poll->wait->stages,
                            poll->wait->finger_present, poll->wait->generation);
    g_main_loop_quit(poll->wait->loop);
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static gchar **
run_enroll_or_verify(Operation *op, GDBusConnection *bus, gboolean enroll,
                     gboolean *success, gchar **message, guint *stages_passed,
                     guint *stages_total, guint *retries, gchar **metric_outcome,
                     GError **error)
{
  if (!call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, "Claim",
                         g_variant_new("(s)", ""), op->cancel, error))
    return NULL;

  SignalWait wait = {0};
  wait.context = g_main_context_new();
  g_main_context_push_thread_default(wait.context);
  wait.loop = g_main_loop_new(wait.context, FALSE);
  wait.app = op->app;
  wait.enrolling = enroll;
  wait.generation = op->generation;
  wait.started_us = g_get_monotonic_time();
  guint properties_sub = g_dbus_connection_signal_subscribe(
    bus, FPRINT_NAME, DBUS_PROPERTIES_IFACE, "PropertiesChanged",
    op->device_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
    device_properties_changed, &wait, NULL);
  g_autoptr(GVariant) props_reply = get_device_properties(bus, op->device_path, op->cancel, NULL);
  if (props_reply) {
    GVariant *props = g_variant_get_child_value(props_reply, 0);
    GVariant *stages = g_variant_lookup_value(props, "num-enroll-stages", G_VARIANT_TYPE_INT32);
    if (stages) {
      gint n_stages = g_variant_get_int32(stages);
      wait.stages = n_stages > 0 ? (guint)n_stages : 0;
      g_variant_unref(stages);
    }
    lookup_boolean_property(props, "finger-present", &wait.finger_present);
    g_variant_unref(props);
  }
  queue_diagram_update(wait.app, wait.stage, wait.stages, wait.finger_present,
                       wait.generation);
  guint sub = g_dbus_connection_signal_subscribe(bus, FPRINT_NAME, FPRINT_DEVICE_IFACE,
                                                  enroll ? "EnrollStatus" : "VerifyStatus",
                                                  op->device_path, NULL,
                                                  G_DBUS_SIGNAL_FLAGS_NONE,
                                                  status_signal, &wait, NULL);
  GVariant *reply = call_sync(bus, op->device_path, FPRINT_DEVICE_IFACE,
                              enroll ? "EnrollStart" : "VerifyStart",
                              g_variant_new("(s)", op->finger), op->cancel, error);
  if (!reply) {
    *stages_passed = enroll ? wait.stage : 0;
    *stages_total = enroll ? wait.stages : 0;
    *retries = wait.retries;
    g_dbus_connection_signal_unsubscribe(bus, sub);
    g_dbus_connection_signal_unsubscribe(bus, properties_sub);
    g_autoptr(GError) release_error = NULL;
    call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, "Release", NULL, NULL, &release_error);
    combine_cleanup_error(error, g_steal_pointer(&release_error),
                          "fprintd could not release the reader");
    g_main_loop_unref(wait.loop);
    g_free(wait.message);
    g_free(wait.terminal_status);
    g_main_context_pop_thread_default(wait.context);
    g_main_context_unref(wait.context);
    return NULL;
  }
  g_variant_unref(reply);

  struct { SignalWait *wait; GCancellable *cancel; } poll = { &wait, op->cancel };
  GSource *timeout = g_timeout_source_new(100);
  g_source_set_callback(timeout, cancel_poll, &poll, NULL);
  g_source_attach(timeout, wait.context);
  g_main_loop_run(wait.loop);
  g_source_destroy(timeout);
  g_source_unref(timeout);
  g_dbus_connection_signal_unsubscribe(bus, sub);
  g_dbus_connection_signal_unsubscribe(bus, properties_sub);
  g_autoptr(GError) stop_error = NULL;
  call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE,
                    enroll ? "EnrollStop" : "VerifyStop", NULL, NULL, &stop_error);
  g_autoptr(GError) release_error = NULL;
  call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, "Release", NULL, NULL, &release_error);

  *success = wait.success;
  *message = g_strdup(wait.message ? wait.message : "Operation finished.");
  if (release_error) {
    g_autofree gchar *release_text = error_message(release_error);
    *success = FALSE;
    g_free(*message);
    if (stop_error) {
      g_autofree gchar *stop_text = error_message(stop_error);
      *message = g_strdup_printf("The operation finished, but reader cleanup failed. Stop: %s Release: %s Run a health check before retrying.", stop_text, release_text);
    } else {
      *message = g_strdup_printf("The operation finished, but fprintd could not release the reader: %s Run a health check before retrying.", release_text);
    }
  }
  *stages_passed = enroll ? wait.stage : 0;
  *stages_total = enroll ? wait.stages : 0;
  *retries = wait.retries;
  if (!enroll)
    *metric_outcome = g_strdup(verify_metric_outcome(wait.terminal_status,
      op->cancel && g_cancellable_is_cancelled(op->cancel)));
  g_main_loop_unref(wait.loop);
  g_main_context_pop_thread_default(wait.context);
  g_main_context_unref(wait.context);
  g_free(wait.message);
  g_free(wait.terminal_status);
  if (enroll && *success)
    return list_prints(bus, op->device_path, NULL, error);
  return NULL;
}

static const gchar *
operation_action(OperationKind kind)
{
  switch (kind) {
  case OP_ENROLL: return "enroll";
  case OP_VERIFY: return "test";
  case OP_DELETE: return "delete";
  case OP_DELETE_ALL: return "delete-all";
  }
  return "operation";
}

static void
operation_worker(GTask *task, gpointer source G_GNUC_UNUSED,
                 gpointer task_data, GCancellable *cancel)
{
  Operation *op = task_data;
  gint64 started_us = g_get_monotonic_time();
  g_autoptr(GError) error = NULL;
  g_autoptr(GDBusConnection) bus = connect_system_bus(cancel, &error);
  if (!bus) {
    record_metric(op->app, operation_action(op->kind),
                  g_get_monotonic_time() - started_us, 0, 0, 0,
                  cancel && g_cancellable_is_cancelled(cancel) ? "cancelled" :
                  op->kind == OP_VERIFY ? "technical-failure" : "failure");
    g_task_return_error(task, g_steal_pointer(&error));
    return;
  }
  OperationResult *result = g_new0(OperationResult, 1);
  result->app = op->app;
  result->kind = op->kind;
  result->device_path = g_strdup(op->device_path);
  result->finger = g_strdup(op->finger);

  if (op->kind == OP_ENROLL || op->kind == OP_VERIFY) {
    result->prints = run_enroll_or_verify(op, bus, op->kind == OP_ENROLL,
                                          &result->ok, &result->message,
                                          &result->stages_passed, &result->stages_total,
                                          &result->retries, &result->metric_outcome, &error);
    if (error) {
      g_free(result->message);
      result->message = error_message(error);
      g_clear_error(&error);
      result->ok = FALSE;
    }
    if (op->kind == OP_VERIFY && !result->metric_outcome)
      result->metric_outcome = g_strdup(cancel && g_cancellable_is_cancelled(cancel)
        ? "cancelled" : "technical-failure");
    if (op->kind == OP_ENROLL && result->ok) {
      if (!has_enrolled_finger(result->prints, op->finger)) {
        result->ok = FALSE;
        g_free(result->message);
        result->message = g_strdup("Enrollment finished, but fprintd did not confirm this finger in the current account. Run a reader health check before retrying.");
      } else {
        g_free(result->message);
        result->message = g_strdup("Fingerprint saved and verified in fprintd for this account.");
      }
    }
  } else {
    gboolean claimed = call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, "Claim",
                                         g_variant_new("(s)", ""), cancel, &error);
    if (claimed) {
      GVariant *reply = call_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, delete_method(op->kind),
                                  op->kind == OP_DELETE ? g_variant_new("(s)", op->finger) : NULL,
                                  cancel, &error);
      result->ok = reply != NULL;
      if (reply)
        g_variant_unref(reply);
      g_autoptr(GError) release_error = NULL;
      call_discard_sync(bus, op->device_path, FPRINT_DEVICE_IFACE, "Release", NULL, NULL, &release_error);
      if (release_error) {
        result->ok = FALSE;
        combine_cleanup_error(&error, g_steal_pointer(&release_error),
                              "fprintd could not release the reader");
      }
    }
    result->message = error ? error_message(error) : g_strdup(result->ok ? "Fingerprint removed." : "Fingerprint could not be removed.");
    g_clear_error(&error);
    if (result->ok) {
      g_autoptr(GError) verify_error = NULL;
      result->prints = list_prints(bus, op->device_path, cancel, &verify_error);
      if (error_is_no_enrolled_prints(verify_error)) {
        g_clear_error(&verify_error);
        result->prints = g_new0(gchar *, 1);
      }
      if (verify_error) {
        result->ok = FALSE;
        g_free(result->message);
        result->message = error_message(verify_error);
      } else if ((op->kind == OP_DELETE && has_enrolled_finger(result->prints, op->finger)) ||
                 (op->kind == OP_DELETE_ALL && result->prints && result->prints[0])) {
        result->ok = FALSE;
        g_free(result->message);
        result->message = g_strdup("fprintd accepted the removal request, but the account list still contains fingerprints. Run a health check before retrying.");
      } else {
        g_free(result->message);
        result->message = g_strdup(op->kind == OP_DELETE_ALL
          ? "All fingerprints were removed and verified for this account."
          : "Fingerprint was removed and verified for this account.");
      }
    }
  }
  record_metric(op->app, operation_action(op->kind),
                g_get_monotonic_time() - started_us,
                result->stages_passed, result->stages_total, result->retries,
                op->kind == OP_VERIFY ? result->metric_outcome :
                result->ok ? "success" : (cancel && g_cancellable_is_cancelled(cancel) ? "cancelled" : "failure"));
  close_system_bus(bus);
  g_task_return_pointer(task, result, (GDestroyNotify)g_free);
}

static void refresh_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data);
static void start_operation(AppState *app, OperationKind kind, const gchar *finger);
static void confirm_remove(AppState *app, OperationKind kind, const gchar *finger);

static gchar *
finger_label(const gchar *finger)
{
  if (!finger) return g_strdup("Fingerprint");
  g_autofree gchar *path = g_build_filename(g_get_user_config_dir(),
                                             "fingerprint-driver-hardware",
                                             "finger-labels.ini", NULL);
  g_autoptr(GKeyFile) key_file = g_key_file_new();
  if (g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, NULL)) {
    g_autofree gchar *custom = g_key_file_get_string(key_file, "finger-labels", finger, NULL);
    if (custom && *g_strstrip(custom))
      return g_steal_pointer(&custom);
  }
  gchar *copy = g_strdup(finger);
  for (gchar *p = copy; *p; p++) {
    if (*p == '-') *p = ' ';
    else if (p == copy || p[-1] == ' ') *p = g_ascii_toupper(*p);
  }
  return copy;
}

static gboolean
store_finger_label(const gchar *finger, const gchar *label, GError **error)
{
  g_autofree gchar *path = g_build_filename(g_get_user_config_dir(),
                                             "fingerprint-driver-hardware",
                                             "finger-labels.ini", NULL);
  g_autofree gchar *directory = g_path_get_dirname(path);
  g_autoptr(GKeyFile) key_file = g_key_file_new();
  if (g_file_test(path, G_FILE_TEST_EXISTS) &&
      !g_key_file_load_from_file(key_file, path, G_KEY_FILE_KEEP_COMMENTS, error))
    return FALSE;
  if (label && *label)
    g_key_file_set_string(key_file, "finger-labels", finger, label);
  else if (!g_key_file_remove_key(key_file, "finger-labels", finger, NULL)) {
    /* A missing custom name already means the default system label is shown. */
    return TRUE;
  }
  if (g_mkdir_with_parents(directory, 0700) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "Could not create the private fingerprint label directory: %s", g_strerror(errno));
    return FALSE;
  }
  (void)chmod(directory, 0700);
  gsize length = 0;
  g_autofree gchar *contents = g_key_file_to_data(key_file, &length, error);
  if (!contents)
    return FALSE;
  if (!g_file_set_contents_full(path, contents, (gssize)length,
                                G_FILE_SET_CONTENTS_CONSISTENT, 0600, error))
    return FALSE;
  (void)chmod(path, 0600);
  return TRUE;
}

static gboolean
clear_finger_labels(GError **error)
{
  g_autofree gchar *path = g_build_filename(g_get_user_config_dir(),
                                             "fingerprint-driver-hardware",
                                             "finger-labels.ini", NULL);
  if (g_unlink(path) == 0 || errno == ENOENT)
    return TRUE;
  g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
              "Could not clear custom fingerprint names: %s", g_strerror(errno));
  return FALSE;
}

typedef struct {
  AppState *app;
  OperationKind kind;
  gchar *finger;
} ConfirmAction;

static void
confirm_action_done(GObject *source, GAsyncResult *res, gpointer user_data)
{
  ConfirmAction *action = user_data;
  g_autoptr(GError) error = NULL;
  gint choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), res, &error);
  if (!error && choice == 1)
    start_operation(action->app, action->kind, action->finger);
  g_free(action->finger);
  g_free(action);
}

static void
confirm_remove(AppState *app, OperationKind kind, const gchar *finger)
{
  gboolean remove_all = kind == OP_DELETE_ALL;
  g_autofree gchar *name = remove_all ? NULL : finger_label(finger);
  GtkAlertDialog *dialog = gtk_alert_dialog_new(remove_all ? "Remove every fingerprint?" : "Remove %s?",
                                                remove_all ? "" : name);
  gtk_alert_dialog_set_detail(dialog,
    remove_all ? "This removes all fingerprints for your current Linux account. Other users are not affected."
               : "This removes the selected fingerprint for your current Linux account.");
  const gchar *buttons[] = { "Cancel", "Remove", NULL };
  gtk_alert_dialog_set_buttons(dialog, buttons);
  gtk_alert_dialog_set_cancel_button(dialog, 0);
  gtk_alert_dialog_set_default_button(dialog, 0);
  ConfirmAction *action = g_new0(ConfirmAction, 1);
  action->app = app;
  action->kind = kind;
  action->finger = g_strdup(finger);
  gtk_alert_dialog_choose(dialog, GTK_WINDOW(app->window), NULL, confirm_action_done, action);
  g_object_unref(dialog);
}

static void
verify_clicked(GtkButton *button, gpointer user_data)
{
  start_operation(user_data, OP_VERIFY, g_object_get_data(G_OBJECT(button), "finger"));
}

static void
delete_clicked(GtkButton *button, gpointer user_data)
{
  confirm_remove(user_data, OP_DELETE, g_object_get_data(G_OBJECT(button), "finger"));
}

static void rebuild_prints(AppState *app, gchar **prints);

static void
rebuild_finger_choices(AppState *app)
{
  if (!app || !app->finger_drop_down)
    return;

  g_autofree gchar *selected_name = NULL;
  GtkStringObject *selected = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(app->finger_drop_down));
  if (selected)
    selected_name = g_strdup(gtk_string_object_get_string(selected));

  const gboolean can_filter = app->authenticated && app->prints_loaded && app->prints_current;
  GtkStringList *model = gtk_string_list_new(NULL);
  for (guint i = 0; finger_names[i]; i++) {
    if (!can_filter || finger_slot_available(app->prints_cache, finger_names[i]))
      gtk_string_list_append(model, finger_names[i]);
  }

  const guint count = g_list_model_get_n_items(G_LIST_MODEL(model));
  guint selected_index = GTK_INVALID_LIST_POSITION;
  for (guint i = 0; i < count; i++) {
    if (g_strcmp0(selected_name, gtk_string_list_get_string(model, i)) == 0) {
      selected_index = i;
      break;
    }
  }
  if (selected_index == GTK_INVALID_LIST_POSITION && count > 0)
    selected_index = 0;

  gtk_drop_down_set_model(GTK_DROP_DOWN(app->finger_drop_down), G_LIST_MODEL(model));
  gtk_drop_down_set_selected(GTK_DROP_DOWN(app->finger_drop_down), selected_index);
  g_object_unref(model);

  const gboolean has_choices = count > 0;
  const gboolean enabled = app->authenticated && app->device_ready && app->prints_current &&
                           !app->busy && has_choices;
  gtk_widget_set_sensitive(app->finger_drop_down, enabled);
  if (app->enroll_button) {
    gtk_widget_set_sensitive(app->enroll_button, enabled);
    gtk_widget_set_tooltip_text(app->enroll_button, has_choices ? NULL :
      "All finger positions are enrolled. Remove a saved fingerprint before enrolling it again.");
  }
}

typedef struct {
  AppState *app;
  gchar *finger;
  GtkWidget *dialog;
  GtkWidget *entry;
  GtkWidget *error_label;
} RenameAction;

static void
rename_action_free(RenameAction *action)
{
  if (!action)
    return;
  g_free(action->finger);
  g_free(action);
}

static gboolean
rename_dialog_close_request(GtkWindow *window G_GNUC_UNUSED, gpointer user_data)
{
  rename_action_free(user_data);
  return FALSE;
}

static void
rename_cancel_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  gtk_window_close(GTK_WINDOW(user_data));
}

static void
rename_save_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  RenameAction *action = user_data;
  g_autofree gchar *name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(action->entry)));
  g_strstrip(name);
  g_autoptr(GError) error = NULL;
  if (!store_finger_label(action->finger, name, &error)) {
    g_autofree gchar *message = g_strdup_printf("Could not save this display name: %s",
                                                 error ? error->message : "unknown file error");
    set_label(action->error_label, message);
    return;
  }
  rebuild_prints(action->app, action->app->prints_cache);
  set_label(action->app->enroll_label,
            *name ? "Fingerprint display name updated." : "Default fingerprint name restored.");
  gtk_window_close(GTK_WINDOW(action->dialog));
}

static void
rename_clicked(GtkButton *button, gpointer user_data)
{
  AppState *app = user_data;
  const gchar *finger = g_object_get_data(G_OBJECT(button), "finger");
  if (app->busy || !finger)
    return;
  g_autofree gchar *current = finger_label(finger);
  GtkWidget *dialog = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(dialog), "Rename fingerprint");
  gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(app->window));
  gtk_window_set_default_size(GTK_WINDOW(dialog), 420, -1);
  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  gtk_widget_set_margin_top(content, 20);
  gtk_widget_set_margin_bottom(content, 20);
  gtk_widget_set_margin_start(content, 20);
  gtk_widget_set_margin_end(content, 20);
  gtk_window_set_child(GTK_WINDOW(dialog), content);
  GtkWidget *hint = gtk_label_new("This name is saved only in this app. Leave it blank to restore the system finger name.");
  gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
  gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
  gtk_widget_add_css_class(hint, "dim-label");
  gtk_box_append(GTK_BOX(content), hint);
  GtkWidget *entry = gtk_entry_new();
  gtk_entry_set_max_length(GTK_ENTRY(entry), 40);
  gtk_editable_set_text(GTK_EDITABLE(entry), current);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  gtk_widget_set_margin_top(entry, 8);
  gtk_box_append(GTK_BOX(content), entry);
  GtkWidget *error_label = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(error_label), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(error_label), TRUE);
  gtk_widget_add_css_class(error_label, "error");
  gtk_box_append(GTK_BOX(content), error_label);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *cancel = gtk_button_new_with_label("Cancel");
  GtkWidget *save = gtk_button_new_with_label("Save name");
  gtk_widget_add_css_class(save, "suggested-action");
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), save);
  gtk_box_append(GTK_BOX(content), buttons);
  gtk_window_set_default_widget(GTK_WINDOW(dialog), save);

  RenameAction *action = g_new0(RenameAction, 1);
  action->app = app;
  action->finger = g_strdup(finger);
  action->dialog = dialog;
  action->entry = entry;
  action->error_label = error_label;
  g_signal_connect(dialog, "close-request", G_CALLBACK(rename_dialog_close_request), action);
  g_signal_connect(cancel, "clicked", G_CALLBACK(rename_cancel_clicked), dialog);
  g_signal_connect(save, "clicked", G_CALLBACK(rename_save_clicked), action);
  g_signal_connect(entry, "activate", G_CALLBACK(rename_save_clicked), action);
  gtk_window_present(GTK_WINDOW(dialog));
  gtk_widget_grab_focus(entry);
}

static void
show_confirmation(AppState *app, const gchar *title, const gchar *body)
{
  if (app->toast_overlay)
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(app->toast_overlay), adw_toast_new(body));
  g_autofree gchar *notification_id = g_uuid_string_random();
  GNotification *notification = g_notification_new(title);
  g_notification_set_body(notification, body);
  g_autoptr(GIcon) icon = G_ICON(g_themed_icon_new(APP_ID));
  g_notification_set_icon(notification, icon);
  g_application_send_notification(G_APPLICATION(app->application), notification_id, notification);
  g_object_unref(notification);
}

static void
rebuild_prints(AppState *app, gchar **prints)
{
  rebuild_finger_choices(app);
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(app->prints_box)) != NULL)
    gtk_list_box_remove(GTK_LIST_BOX(app->prints_box), child);

  if (!app->authenticated) {
    GtkWidget *empty = gtk_label_new("Unlock fingerprint access to view this account’s saved fingerprints.");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 8);
    gtk_list_box_append(GTK_LIST_BOX(app->prints_box), empty);
    return;
  }
  if (!app->prints_loaded) {
    GtkWidget *empty = gtk_label_new("Could not read the saved fingerprints. Use refresh to try again.");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 8);
    gtk_list_box_append(GTK_LIST_BOX(app->prints_box), empty);
    return;
  }
  if (!prints || !prints[0]) {
    GtkWidget *empty = gtk_label_new("No fingerprints enrolled for this account.");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 8);
    gtk_list_box_append(GTK_LIST_BOX(app->prints_box), empty);
    return;
  }
  for (guint i = 0; prints[i]; i++) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    g_autofree gchar *pretty_name = finger_label(prints[i]);
    GtkWidget *name = gtk_label_new(pretty_name);
    GtkWidget *verify = gtk_button_new_with_label("Test match");
    GtkWidget *rename = gtk_button_new_with_label("Rename");
    GtkWidget *remove = gtk_button_new_with_label("Remove");
    gtk_widget_set_sensitive(verify, app->authenticated && app->device_ready && app->prints_current);
    gtk_widget_set_sensitive(rename, app->authenticated && app->prints_current);
    gtk_widget_set_sensitive(remove, app->authenticated && app->device_ready && app->prints_current);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_box_append(GTK_BOX(row), name);
    gtk_box_append(GTK_BOX(row), verify);
    gtk_box_append(GTK_BOX(row), rename);
    gtk_box_append(GTK_BOX(row), remove);
    g_object_set_data_full(G_OBJECT(verify), "finger", g_strdup(prints[i]), g_free);
    g_object_set_data_full(G_OBJECT(rename), "finger", g_strdup(prints[i]), g_free);
    g_object_set_data_full(G_OBJECT(remove), "finger", g_strdup(prints[i]), g_free);
    g_signal_connect(verify, "clicked", G_CALLBACK(verify_clicked), app);
    g_signal_connect(rename, "clicked", G_CALLBACK(rename_clicked), app);
    g_signal_connect(remove, "clicked", G_CALLBACK(delete_clicked), app);
    gtk_list_box_append(GTK_LIST_BOX(app->prints_box), row);
  }
}

static void
operation_done(GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  AppState *app = user_data;
  g_autoptr(GError) error = NULL;
  OperationResult *result = g_task_propagate_pointer(G_TASK(res), &error);
  app->operation_generation++;
  app->busy = FALSE;
  app->diagram_finger_present = FALSE;
  if (app->finger_presence_label)
    set_label(app->finger_presence_label, "No live scan is active.");
  gtk_widget_set_sensitive(app->enroll_button, app->device_path != NULL);
  gtk_widget_set_sensitive(app->finger_drop_down, app->device_path != NULL);
  gtk_widget_set_sensitive(app->remove_all_button, app->device_path != NULL);
  gtk_widget_set_sensitive(app->prints_box, TRUE);
  gtk_widget_set_visible(app->cancel_button, FALSE);
  gtk_spinner_stop(GTK_SPINNER(app->busy_spinner));
  gtk_widget_set_visible(app->busy_spinner, FALSE);
  if (error) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress), 0.0);
    g_autofree gchar *msg = error_message(error);
    set_label(app->enroll_label, msg);
  } else if (result) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress),
                                  result->ok && result->message && g_str_has_prefix(result->message, "Fingerprint saved") ? 1.0 : 0.0);
    set_label(app->enroll_label, result->message);
    if (result->ok && result->kind == OP_VERIFY)
      show_confirmation(app, "Fingerprint verified", "The reader matched the selected enrolled fingerprint.");
    else if (result->ok && result->kind == OP_ENROLL)
      show_confirmation(app, "Fingerprint added", "The new fingerprint is saved for this Linux account.");
    if (result->ok && result->kind == OP_DELETE) {
      g_autoptr(GError) label_error = NULL;
      if (!store_finger_label(result->finger, "", &label_error)) {
        g_autofree gchar *message = g_strdup_printf("Fingerprint removed, but its app display name could not be cleared: %s",
                                                     label_error->message);
        set_label(app->enroll_label, message);
      }
    } else if (result->ok && result->kind == OP_DELETE_ALL) {
      g_autoptr(GError) label_error = NULL;
      if (!clear_finger_labels(&label_error)) {
        g_autofree gchar *message = g_strdup_printf("Fingerprints removed, but custom app names could not be cleared: %s",
                                                     label_error->message);
        set_label(app->enroll_label, message);
      }
    }
    app->diagram_stages = result->stages_passed;
    app->diagram_total = result->stages_total;
    app->diagram_finger_present = FALSE;
    if (app->finger_presence_label)
      set_label(app->finger_presence_label, "Waiting for the next scan · accepted scan marks stay green.");
    gtk_widget_queue_draw(app->fingerprint_diagram);
    if (result->prints)
    {
      g_strfreev(app->prints_cache);
      app->prints_cache = g_strdupv(result->prints);
      app->prints_loaded = TRUE;
      app->prints_current = TRUE;
      rebuild_prints(app, app->prints_cache);
    }
    g_strfreev(result->prints);
    g_free(result->metric_outcome);
    g_free(result->message);
    g_free(result->device_path);
    g_free(result->finger);
    g_free(result);
  }
  g_clear_object(&app->operation_cancel);
}

static void
auth_check_done(GObject *source, GAsyncResult *res, gpointer user_data)
{
  AppState *app = user_data;
  GSubprocess *process = G_SUBPROCESS(source);
  g_autoptr(GError) error = NULL;
  gboolean authorized = g_subprocess_wait_check_finish(process, res, &error);
  app->auth_pending = FALSE;
  gtk_widget_set_sensitive(app->access_button, TRUE);
  if (authorized) {
    app->authenticated = TRUE;
    gtk_button_set_label(GTK_BUTTON(app->access_button), "Fingerprint access unlocked");
    gtk_widget_set_sensitive(app->access_button, FALSE);
    gtk_widget_set_sensitive(app->refresh_button, TRUE);
    set_label(app->device_title, "Fingerprint access unlocked");
    set_label(app->health_label, "Checking reader");
    gtk_widget_remove_css_class(app->health_label, "error");
    gtk_widget_remove_css_class(app->health_label, "success");
    rebuild_prints(app, app->prints_cache);
    refresh_clicked(NULL, app);
    return;
  }

  gint exit_status = -1;
  if (g_subprocess_get_if_exited(process))
    exit_status = g_subprocess_get_exit_status(process);
  gtk_widget_remove_css_class(app->health_label, "success");
  gtk_widget_add_css_class(app->health_label, "error");
  set_label(app->health_label, "Authentication required");
  if (exit_status == 2) {
    set_label(app->detail_label, "No desktop PolicyKit authentication agent responded. Sign in to your desktop session and try again.");
  } else if (exit_status == 3) {
    set_label(app->detail_label, "Authentication was cancelled. The app has not loaded your saved fingerprints.");
  } else if (exit_status == 1) {
    set_label(app->detail_label, "Authentication was not granted. Your saved fingerprints remain hidden.");
  } else {
    g_autofree gchar *message = g_strdup_printf("Could not complete the system authentication check: %s",
      error ? error->message : "unknown PolicyKit error");
    set_label(app->detail_label, message);
  }
}

static void
authenticate_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  AppState *app = user_data;
  if (app->auth_pending || app->authenticated)
    return;
  g_autofree gchar *pid = g_strdup_printf("%ld", (long)getpid());
  g_autoptr(GError) error = NULL;
  GSubprocess *process = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                          G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                          &error,
                                          "/usr/bin/pkcheck",
                                          "--action-id", AUTH_ACTION,
                                          "--process", pid,
                                          "--allow-user-interaction",
                                          NULL);
  if (!process) {
    gtk_widget_remove_css_class(app->health_label, "success");
    gtk_widget_add_css_class(app->health_label, "error");
    set_label(app->health_label, "System authentication unavailable");
    g_autofree gchar *message = g_strdup_printf("Could not start PolicyKit: %s. Check that polkitd and a desktop authentication agent are installed.",
                                                error ? error->message : "pkcheck was not found");
    set_label(app->detail_label, message);
    return;
  }

  app->auth_pending = TRUE;
  gtk_widget_set_sensitive(app->access_button, FALSE);
  gtk_button_set_label(GTK_BUTTON(app->access_button), "Waiting for system authentication…");
  gtk_widget_remove_css_class(app->health_label, "error");
  set_label(app->health_label, "Authentication required");
  set_label(app->detail_label, "Complete the password prompt from your desktop. The app does not receive or store your password.");
  g_subprocess_wait_check_async(process, NULL, auth_check_done, app);
  g_object_unref(process);
}

static void
start_operation(AppState *app, OperationKind kind, const gchar *finger)
{
  if (app->busy || !app->authenticated || !app->device_ready || !app->device_path)
    return;
  if (kind == OP_ENROLL && app->prints_current && has_enrolled_finger(app->prints_cache, finger)) {
    set_label(app->enroll_label, "This finger position is already enrolled. Remove it first, then refresh before enrolling again.");
    return;
  }
  app->busy = TRUE;
  app->operation_generation++;
  app->operation_cancel = g_cancellable_new();
  gtk_widget_set_sensitive(app->enroll_button, FALSE);
  gtk_widget_set_sensitive(app->finger_drop_down, FALSE);
  gtk_widget_set_sensitive(app->remove_all_button, FALSE);
  gtk_widget_set_sensitive(app->prints_box, FALSE);
  gtk_widget_set_visible(app->cancel_button, kind == OP_ENROLL || kind == OP_VERIFY);
  gtk_spinner_start(GTK_SPINNER(app->busy_spinner));
  gtk_widget_set_visible(app->busy_spinner, TRUE);
  set_label(app->enroll_label, kind == OP_ENROLL ?
                                 "If prints already exist on the reader, the first touch checks for a duplicate. Follow the touch and lift prompts…" :
                                 kind == OP_VERIFY ? "Starting fingerprint check…" : "Updating saved fingerprints…");
  app->diagram_stages = 0;
  app->diagram_total = 0;
  app->diagram_finger_present = FALSE;
  set_label(app->finger_presence_label, "Waiting for sensor contact.");
  gtk_widget_queue_draw(app->fingerprint_diagram);
  Operation *op = g_new0(Operation, 1);
  op->kind = kind;
  op->app = app;
  op->device_path = g_strdup(app->device_path);
  op->finger = g_strdup(finger ? finger : "right-index-finger");
  op->generation = app->operation_generation;
  op->cancel = g_object_ref(app->operation_cancel);
  GTask *task = g_task_new(NULL, app->operation_cancel, operation_done, app);
  g_task_set_task_data(task, op, (GDestroyNotify)operation_free);
  g_task_run_in_thread(task, operation_worker);
  g_object_unref(task);
}

static void
health_done(GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  AppState *app = user_data;
  g_autoptr(GError) error = NULL;
  HealthResult *result = g_task_propagate_pointer(G_TASK(res), &error);
  app->busy = FALSE;
  gtk_spinner_stop(GTK_SPINNER(app->busy_spinner));
  gtk_widget_set_visible(app->busy_spinner, FALSE);
  gtk_widget_set_sensitive(app->prints_box, TRUE);
  if (!result) {
    g_clear_pointer(&app->device_path, g_free);
    app->device_ready = FALSE;
    app->prints_current = FALSE;
    g_autofree gchar *msg = error_message(error);
    gtk_widget_remove_css_class(app->health_label, "success");
    gtk_widget_add_css_class(app->health_label, "error");
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) && strstr(msg, "USB reader")) {
      set_label(app->device_title, "Fingerprint reader detected");
      set_label(app->health_label, "Not available through fprintd");
    } else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
      set_label(app->device_title, "No supported fingerprint reader found");
      set_label(app->health_label, "Check the USB connection and supported hardware list");
    } else {
      set_label(app->device_title, "Fingerprint reader check failed");
      set_label(app->health_label, "Check needed");
    }
    set_label(app->detail_label, msg);
    gtk_widget_set_sensitive(app->enroll_button, FALSE);
    gtk_widget_set_sensitive(app->finger_drop_down, FALSE);
    gtk_widget_set_sensitive(app->remove_all_button, FALSE);
    rebuild_prints(app, app->prints_cache);
    gtk_widget_set_visible(app->cancel_button, FALSE);
    g_clear_object(&app->operation_cancel);
    return;
  }
  g_free(app->device_path);
  app->device_path = g_strdup(result->device_path);
  app->device_ready = result->device_ready;
  if (result->prints_loaded) {
    g_strfreev(app->prints_cache);
    app->prints_cache = g_strdupv(result->prints);
    app->prints_loaded = TRUE;
    app->prints_current = TRUE;
  } else {
    app->prints_current = FALSE;
  }
  set_label(app->device_title, result->device_name ? result->device_name : "Fingerprint reader detected");
  set_label(app->health_label, result->device_ready ? "Reader ready" : "Reader unavailable");
  gtk_widget_remove_css_class(app->health_label, "success");
  gtk_widget_remove_css_class(app->health_label, "error");
  gtk_widget_add_css_class(app->health_label, result->device_ready ? "success" : "error");
  g_autofree gchar *details = result->device_ready
    ? g_strdup_printf("%s · %s scan · %d enrollment stages",
                      result->health_message ? result->health_message : "Reader check complete",
                      result->scan_type ? result->scan_type : "unknown", result->stages)
    : g_strdup(result->health_message ? result->health_message : "The reader could not be opened.");
  if (result->prints_message) {
    g_autofree gchar *with_list_error = g_strdup_printf("%s Saved fingerprints could not be read: %s",
                                                         details, result->prints_message);
    g_free(details);
    details = g_steal_pointer(&with_list_error);
  }
  set_label(app->detail_label, details);
  gtk_widget_set_sensitive(app->enroll_button, result->device_ready);
  gtk_widget_set_sensitive(app->finger_drop_down, result->device_ready);
  gtk_widget_set_sensitive(app->remove_all_button, result->device_ready && app->prints_current &&
                                                       app->prints_cache && app->prints_cache[0]);
  rebuild_prints(app, app->prints_cache);
  health_result_free(result);
  gtk_widget_set_visible(app->cancel_button, FALSE);
  g_clear_object(&app->operation_cancel);
}

static void
refresh_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  AppState *app = user_data;
  if (app->busy || !app->authenticated)
    return;
  app->busy = TRUE;
  app->prints_current = FALSE;
  app->operation_cancel = g_cancellable_new();
  gtk_widget_set_sensitive(app->enroll_button, FALSE);
  gtk_widget_set_sensitive(app->finger_drop_down, FALSE);
  gtk_widget_set_sensitive(app->remove_all_button, FALSE);
  gtk_widget_set_sensitive(app->prints_box, FALSE);
  gtk_spinner_start(GTK_SPINNER(app->busy_spinner));
  gtk_widget_set_visible(app->busy_spinner, TRUE);
  gtk_widget_set_visible(app->cancel_button, TRUE);
  gtk_widget_remove_css_class(app->health_label, "success");
  gtk_widget_remove_css_class(app->health_label, "error");
  set_label(app->health_label, "Checking reader and fprintd…");
  set_label(app->detail_label, "Reading saved fingerprints for this account, then checking the reader.");
  GTask *task = g_task_new(NULL, app->operation_cancel, health_done, app);
  g_task_set_task_data(task, app, NULL);
  g_task_run_in_thread(task, health_worker);
  g_object_unref(task);
}

static void
enroll_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  AppState *app = user_data;
  GtkStringObject *selected = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(app->finger_drop_down));
  start_operation(app, OP_ENROLL,
                  selected ? gtk_string_object_get_string(selected) : "right-index-finger");
}

static void
cancel_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  AppState *app = user_data;
  if (app->operation_cancel)
    g_cancellable_cancel(app->operation_cancel);
}

static void
delete_all_clicked(GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  confirm_remove(user_data, OP_DELETE_ALL, NULL);
}

static gboolean
close_requested(GtkWindow *window G_GNUC_UNUSED, gpointer user_data)
{
  AppState *app = user_data;
  if (app->auth_pending) {
    set_label(app->detail_label, "Finish or cancel the desktop authentication prompt before closing this window.");
    return TRUE;
  }
  if (!app->busy)
    return FALSE;

  set_label(app->enroll_label, "Cancelling safely. Wait for the reader operation to finish before closing.");
  if (app->operation_cancel)
    g_cancellable_cancel(app->operation_cancel);
  return TRUE;
}

static GtkWidget *
make_window(AppState *app)
{
  GtkWidget *window = adw_application_window_new(app->application);
  gtk_window_set_title(GTK_WINDOW(window), "Fingerprint Driver Hardware");
  gtk_window_set_icon_name(GTK_WINDOW(window), APP_ID);
  gtk_window_set_default_size(GTK_WINDOW(window), 760, 720);
  g_signal_connect(window, "close-request", G_CALLBACK(close_requested), app);

  GtkWidget *toolbar = adw_toolbar_view_new();
  GtkWidget *header = adw_header_bar_new();
  app->refresh_button = gtk_button_new_from_icon_name("view-refresh-symbolic");
  gtk_widget_set_tooltip_text(app->refresh_button, "Run hardware health check");
  gtk_widget_set_sensitive(app->refresh_button, FALSE);
  g_signal_connect(app->refresh_button, "clicked", G_CALLBACK(refresh_clicked), app);
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), app->refresh_button);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

  GtkWidget *scroller = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scroller, TRUE);
  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
  gtk_widget_set_margin_top(content, 24);
  gtk_widget_set_margin_bottom(content, 24);
  gtk_widget_set_margin_start(content, 28);
  gtk_widget_set_margin_end(content, 28);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), content);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), scroller);

  GtkWidget *intro = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *title = gtk_label_new("Fingerprint Driver Hardware");
  gtk_widget_add_css_class(title, "title-1");
  gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
  GtkWidget *subtitle = gtk_label_new("Check the reader, enroll carefully, and manage fingerprints for this account.");
  gtk_label_set_xalign(GTK_LABEL(subtitle), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(subtitle), TRUE);
  gtk_widget_add_css_class(subtitle, "dim-label");
  gtk_box_append(GTK_BOX(intro), title);
  gtk_box_append(GTK_BOX(intro), subtitle);
  gtk_box_append(GTK_BOX(content), intro);

  GtkWidget *health_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(health_group), "Reader health");
  GtkWidget *health_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  app->device_title = gtk_label_new("Fingerprint access is locked");
  gtk_widget_add_css_class(app->device_title, "title-3");
  gtk_label_set_xalign(GTK_LABEL(app->device_title), 0.0f);
  app->health_label = gtk_label_new("Authentication required");
  gtk_label_set_xalign(GTK_LABEL(app->health_label), 0.0f);
  gtk_widget_add_css_class(app->health_label, "dim-label");
  app->detail_label = gtk_label_new("Use the desktop authentication prompt to view fingerprints for your current Linux account.");
  gtk_label_set_xalign(GTK_LABEL(app->detail_label), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(app->detail_label), TRUE);
  gtk_widget_add_css_class(app->detail_label, "dim-label");
  app->busy_spinner = gtk_spinner_new();
  gtk_widget_set_visible(app->busy_spinner, FALSE);
  gtk_box_append(GTK_BOX(health_box), app->device_title);
  gtk_box_append(GTK_BOX(health_box), app->health_label);
  gtk_box_append(GTK_BOX(health_box), app->detail_label);
  app->access_button = gtk_button_new_with_label("Unlock fingerprint access");
  gtk_widget_add_css_class(app->access_button, "suggested-action");
  g_signal_connect(app->access_button, "clicked", G_CALLBACK(authenticate_clicked), app);
  gtk_box_append(GTK_BOX(health_box), app->access_button);
  gtk_box_append(GTK_BOX(health_box), app->busy_spinner);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(health_group), health_box);
  gtk_box_append(GTK_BOX(content), health_group);

  GtkWidget *enroll_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(enroll_group), "Guided enrollment");
  GtkWidget *enroll_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  GtkStringList *finger_model = gtk_string_list_new(finger_names);
  app->finger_drop_down = gtk_drop_down_new(G_LIST_MODEL(finger_model), NULL);
  gtk_widget_set_sensitive(app->finger_drop_down, FALSE);
  gtk_box_append(GTK_BOX(enroll_box), app->finger_drop_down);
  GtkWidget *diagram_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_halign(diagram_box, GTK_ALIGN_CENTER);
  app->fingerprint_diagram = gtk_drawing_area_new();
  gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(app->fingerprint_diagram), 180);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(app->fingerprint_diagram), 180);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app->fingerprint_diagram), draw_fingerprint, app, NULL);
  gtk_widget_set_tooltip_text(app->fingerprint_diagram,
                              "The diagram turns green while fprintd reports finger contact. Accepted scan stages stay green after lift.");
  app->finger_presence_label = gtk_label_new("Place one finger flat and centered. During enrollment, lift and vary placement slightly after each accepted scan.");
  gtk_widget_add_css_class(app->finger_presence_label, "dim-label");
  GtkWidget *diagram_caption = gtk_label_new("Green shows live sensor contact; accepted stages stay marked as you make small changes around the same finger.");
  gtk_label_set_wrap(GTK_LABEL(diagram_caption), TRUE);
  gtk_widget_add_css_class(diagram_caption, "dim-label");
  gtk_box_append(GTK_BOX(diagram_box), app->fingerprint_diagram);
  gtk_box_append(GTK_BOX(diagram_box), app->finger_presence_label);
  gtk_box_append(GTK_BOX(diagram_box), diagram_caption);
  gtk_box_append(GTK_BOX(enroll_box), diagram_box);
  app->enroll_label = gtk_label_new("Choose a finger and start at the center. Follow the small repositioning prompts after each accepted scan.");
  gtk_label_set_xalign(GTK_LABEL(app->enroll_label), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(app->enroll_label), TRUE);
  gtk_box_append(GTK_BOX(enroll_box), app->enroll_label);
  app->progress = gtk_progress_bar_new();
  gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app->progress), TRUE);
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress), "Reader-guided progress");
  gtk_box_append(GTK_BOX(enroll_box), app->progress);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  app->enroll_button = gtk_button_new_with_label("Enroll for this account");
  gtk_widget_add_css_class(app->enroll_button, "suggested-action");
  gtk_widget_set_sensitive(app->enroll_button, FALSE);
  g_signal_connect(app->enroll_button, "clicked", G_CALLBACK(enroll_clicked), app);
  app->cancel_button = gtk_button_new_with_label("Cancel");
  gtk_widget_set_visible(app->cancel_button, FALSE);
  g_signal_connect(app->cancel_button, "clicked", G_CALLBACK(cancel_clicked), app);
  gtk_box_append(GTK_BOX(buttons), app->enroll_button);
  gtk_box_append(GTK_BOX(buttons), app->cancel_button);
  gtk_box_append(GTK_BOX(enroll_box), buttons);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(enroll_group), enroll_box);
  gtk_box_append(GTK_BOX(content), enroll_group);

  GtkWidget *prints_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(prints_group), "Saved fingerprints");
  GtkWidget *alias_note = gtk_label_new("Custom names are shown only in this app. Linux authentication keeps using the original finger slot.");
  gtk_label_set_xalign(GTK_LABEL(alias_note), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(alias_note), TRUE);
  gtk_widget_add_css_class(alias_note, "dim-label");
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(prints_group), alias_note);
  GtkWidget *prints_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  GtkWidget *delete_all = gtk_button_new_with_label("Remove all");
  app->remove_all_button = delete_all;
  gtk_widget_set_sensitive(delete_all, FALSE);
  g_signal_connect(delete_all, "clicked", G_CALLBACK(delete_all_clicked), app);
  gtk_box_append(GTK_BOX(prints_header), spacer);
  gtk_box_append(GTK_BOX(prints_header), delete_all);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(prints_group), prints_header);
  app->prints_box = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(app->prints_box), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(app->prints_box, "boxed-list");
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(prints_group), app->prints_box);
  gtk_box_append(GTK_BOX(content), prints_group);
  rebuild_prints(app, NULL);

  GtkWidget *metrics_group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(metrics_group), "Local quality metrics");
  GtkWidget *metrics_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  app->metrics_label = gtk_label_new("Operation records stay on this device.");
  gtk_label_set_xalign(GTK_LABEL(app->metrics_label), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(app->metrics_label), TRUE);
  GtkWidget *metrics_note = gtk_label_new("Test records whether fprintd reported a match, no match, cancellation, or a technical failure, plus timing and retries. Metrics stay in a private local file. Fingerprint images, templates, custom names, and account names are never included in metrics or sent.");
  gtk_label_set_xalign(GTK_LABEL(metrics_note), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(metrics_note), TRUE);
  gtk_widget_add_css_class(metrics_note, "dim-label");
  gtk_box_append(GTK_BOX(metrics_box), app->metrics_label);
  gtk_box_append(GTK_BOX(metrics_box), metrics_note);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(metrics_group), metrics_box);
  gtk_box_append(GTK_BOX(content), metrics_group);
  update_metrics_label(app);

  app->toast_overlay = adw_toast_overlay_new();
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(app->toast_overlay), toolbar);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), app->toast_overlay);
  return window;
}

static void
activate(GtkApplication *application, gpointer user_data)
{
  AppState *app = user_data;
  if (!app->window) {
    app->application = application;
    app->window = make_window(app);
  }
  gtk_window_present(GTK_WINDOW(app->window));
}

int
main(int argc, char **argv)
{
  adw_init();
  g_autoptr(GtkApplication) application = gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  AppState *app = g_new0(AppState, 1);
  g_signal_connect(application, "activate", G_CALLBACK(activate), app);
  gint status = g_application_run(G_APPLICATION(application), argc, argv);
  g_clear_object(&app->operation_cancel);
  g_strfreev(app->prints_cache);
  g_free(app->device_path);
  g_free(app);
  return status;
}
