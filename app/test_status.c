#define main fingerprint_driver_hardware_main
#include "main.c"
#undef main

#include <glib/gstdio.h>

static void
test_enrollment_guidance(void)
{
  g_assert_cmpstr(status_text("enroll-stage-passed", TRUE), ==,
                  "Good scan. Lift your finger, then place it again when prompted.");
  g_assert_cmpstr(status_text("enroll-finger-not-centered", TRUE), ==,
                  "Move your finger to the center of the sensor.");
  g_assert_cmpstr(status_text("enroll-remove-and-retry", TRUE), ==,
                  "Lift your finger completely, then try again.");
  g_assert_cmpstr(status_text("enroll-duplicate", TRUE), ==,
                  "This finger is already enrolled. Choose another finger or remove the old entry.");
  g_assert_cmpstr(status_text("enroll-completed", TRUE), ==,
                  "Fingerprint saved for your current Linux account.");
  g_assert_nonnull(strstr(status_text("enroll-data-full", TRUE),
                           "Deleted sensor records may still occupy flash"));
}

static void
test_enrollment_direction_guidance(void)
{
  g_autofree gchar *guidance = enroll_stage_guidance(1, 9);
  g_assert_nonnull(strstr(guidance, "1 of 9 accepted"));
  g_assert_nonnull(strstr(guidance, "toward the fingertip"));

  g_free(g_steal_pointer(&guidance));
  guidance = enroll_stage_guidance(3, 9);
  g_assert_nonnull(strstr(guidance, "toward the left edge"));

  g_free(g_steal_pointer(&guidance));
  guidance = enroll_stage_guidance(5, 9);
  g_assert_nonnull(strstr(guidance, "clockwise turn"));

  g_free(g_steal_pointer(&guidance));
  guidance = enroll_stage_guidance(11, 16);
  g_assert_nonnull(strstr(guidance, "lower-right edge"));
}

static void
test_verification_guidance(void)
{
  g_assert_cmpstr(status_text("verify-match", FALSE), ==, "Fingerprint verified.");
  g_assert_cmpstr(status_text("verify-no-match", FALSE), ==,
                  "No match. Try again, or enroll this finger again.");
  g_assert_cmpstr(status_text("verify-disconnected", FALSE), ==,
                  "Reader disconnected. Reconnect it and run a health check.");
}

static void
test_verification_metric_outcomes(void)
{
  g_assert_cmpstr(verify_metric_outcome("verify-match", FALSE), ==, "match");
  g_assert_cmpstr(verify_metric_outcome("verify-no-match", FALSE), ==, "no-match");
  g_assert_cmpstr(verify_metric_outcome("verify-unknown-error", FALSE), ==, "technical-failure");
  g_assert_cmpstr(verify_metric_outcome(NULL, TRUE), ==, "cancelled");
}

static void
test_finger_name_formatting(void)
{
  g_autofree gchar *name = finger_label("right-index-finger");
  g_assert_cmpstr(name, ==, "Right Index Finger");
}

static void
test_delete_methods(void)
{
  g_assert_cmpstr(delete_method(OP_DELETE), ==, "DeleteEnrolledFinger");
  g_assert_cmpstr(delete_method(OP_DELETE_ALL), ==, "DeleteEnrolledFingers");
}

static void
test_busy_error_guidance(void)
{
  g_autoptr(GError) error = g_error_new_literal(G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                                                 "Device is busy");
  g_autofree gchar *message = error_message(error);
  g_assert_cmpstr(message, ==, "The reader is busy. Close other fingerprint tools and try again.");
}

static void
test_full_sensor_storage_guidance(void)
{
  g_autoptr(GError) error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED,
    "Sensor shared fingerprint database full (free=12544 of 335872 bytes, need=23240; total DB objects including deleted=22, root entries=1)");
  g_autofree gchar *message = error_message(error);
  g_assert_nonnull(strstr(message, "shared fingerprint database is full"));
  g_assert_nonnull(strstr(message, "free=12544 of 335872 bytes, need=23240"));
  g_assert_nonnull(strstr(message, "total DB objects including deleted=22"));
  g_assert_nonnull(strstr(message, "preserves them because erasing this shared database would remove fingerprints"));
}

static void
test_internal_error_detail_is_preserved(void)
{
  g_autoptr(GError) error = g_dbus_error_new_for_dbus_error(
    "net.reactivated.Fprint.Error.Internal",
    "Release failed with error: Device 06cb:00b7 has not been opened");
  g_autofree gchar *message = error_message(error);
  g_assert_nonnull(strstr(message, "net.reactivated.Fprint.Error.Internal"));
  g_assert_nonnull(strstr(message, "Release failed with error: Device 06cb:00b7 has not been opened"));
}

static void
test_enrollment_is_confirmed_for_selected_finger(void)
{
  gchar *prints[] = { "left-index-finger", "right-thumb", NULL };
  g_assert_true(has_enrolled_finger(prints, "right-thumb"));
  g_assert_false(has_enrolled_finger(prints, "right-index-finger"));
  g_assert_false(has_enrolled_finger(NULL, "right-thumb"));
}

static void
test_enrolled_slots_are_not_available_for_enrollment(void)
{
  gchar *prints[] = { "right-index-finger", NULL };
  g_assert_false(finger_slot_available(prints, "right-index-finger"));
  g_assert_true(finger_slot_available(prints, "left-index-finger"));
  g_assert_true(finger_slot_available(NULL, "right-index-finger"));
}

static void
test_retry_status_classification(void)
{
  g_assert_true(status_is_retry("enroll-retry-scan"));
  g_assert_true(status_is_retry("verify-finger-not-centered"));
  g_assert_true(status_is_retry("enroll-too-fast"));
  g_assert_false(status_is_retry("enroll-stage-passed"));
  g_assert_false(status_is_retry("verify-match"));
}

static void
test_dbus_error_guidance(void)
{
  g_autoptr(GError) error = g_dbus_error_new_for_dbus_error(
    "net.reactivated.Fprint.Error.AlreadyInUse", "device in use");
  g_autofree gchar *message = error_message(error);
  g_assert_cmpstr(message, ==, "The reader is busy. Close other fingerprint tools and try again.");

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("net.reactivated.Fprint.Error.Internal",
                                          "Open failed with error: USB transfer stalled");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "net.reactivated.Fprint.Error.Internal"));
  g_assert_nonnull(strstr(message, "Open failed with error: USB transfer stalled"));

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("org.freedesktop.DBus.Error.ServiceUnknown",
                                          "service not found");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "fprintd is not available on the system bus"));

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("org.freedesktop.DBus.Error.NoReply",
                                          "no reply");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "did not answer in time"));

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("net.reactivated.Fprint.Error.NoEnrolledPrints",
                                          "none enrolled");
  g_assert_true(error_is_no_enrolled_prints(error));

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("net.reactivated.Fprint.Error.DataDuplicate",
                                          "fingerprint already stored");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_cmpstr(message, ==,
                  "This finger is already enrolled. Choose another finger or remove the old entry.");

  g_clear_error(&error);
  error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED,
    "This finger already matches a fingerprint stored on the reader. Remove that enrollment before adding this finger again.");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "matches a print already saved on the reader"));
}

static void
test_dbus_connection_error_guidance(void)
{
  g_autoptr(GError) error = g_dbus_error_new_for_dbus_error(
    "org.freedesktop.DBus.Error.Disconnected", "bus restarted");
  g_autofree gchar *message = error_message(error);
  g_assert_nonnull(strstr(message, "system D-Bus connection closed"));

  g_clear_error(&error);
  error = g_dbus_error_new_for_dbus_error("org.freedesktop.DBus.Error.UnknownMethod",
                                          "method not found");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "rejected an expected request"));

  g_clear_error(&error);
  error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED,
                              "Could not connect: Connection refused");
  g_clear_pointer(&message, g_free);
  message = error_message(error);
  g_assert_nonnull(strstr(message, "system D-Bus is not reachable"));
}

static void
test_finger_present_property_signal(void)
{
  SignalWait wait = { .stage = 2, .stages = 9 };
  GVariantBuilder changed;
  GVariantBuilder invalidated;
  g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&changed, "{sv}", "finger-present", g_variant_new_boolean(TRUE));
  g_variant_builder_init(&invalidated, G_VARIANT_TYPE("as"));
  g_autoptr(GVariant) present_params = g_variant_ref_sink(g_variant_new(
    "(s@a{sv}@as)", FPRINT_DEVICE_IFACE,
    g_variant_builder_end(&changed), g_variant_builder_end(&invalidated)));
  device_properties_changed(NULL, NULL, NULL, NULL, NULL, present_params, &wait);
  g_assert_true(wait.finger_present);

  g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_init(&invalidated, G_VARIANT_TYPE("as"));
  g_variant_builder_add(&invalidated, "s", "finger-present");
  g_autoptr(GVariant) lifted_params = g_variant_ref_sink(g_variant_new(
    "(s@a{sv}@as)", FPRINT_DEVICE_IFACE,
    g_variant_builder_end(&changed), g_variant_builder_end(&invalidated)));
  device_properties_changed(NULL, NULL, NULL, NULL, NULL, lifted_params, &wait);
  g_assert_false(wait.finger_present);
  while (g_main_context_iteration(NULL, FALSE))
    ;
}

int
main(int argc, char **argv)
{
  g_autofree gchar *test_config = g_dir_make_tmp("fingerprint-driver-test-XXXXXX", NULL);
  g_assert_nonnull(test_config);
  g_setenv("XDG_CONFIG_HOME", test_config, TRUE);
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/app/enrollment-guidance", test_enrollment_guidance);
  g_test_add_func("/app/enrollment-direction-guidance", test_enrollment_direction_guidance);
  g_test_add_func("/app/verification-guidance", test_verification_guidance);
  g_test_add_func("/app/verification-metric-outcomes", test_verification_metric_outcomes);
  g_test_add_func("/app/finger-name", test_finger_name_formatting);
  g_test_add_func("/app/delete-methods", test_delete_methods);
  g_test_add_func("/app/busy-error-guidance", test_busy_error_guidance);
  g_test_add_func("/app/full-sensor-storage-guidance", test_full_sensor_storage_guidance);
  g_test_add_func("/app/internal-error-detail", test_internal_error_detail_is_preserved);
  g_test_add_func("/app/enrollment-confirmation", test_enrollment_is_confirmed_for_selected_finger);
  g_test_add_func("/app/enrollment-slot-availability", test_enrolled_slots_are_not_available_for_enrollment);
  g_test_add_func("/app/retry-classification", test_retry_status_classification);
  g_test_add_func("/app/dbus-error-guidance", test_dbus_error_guidance);
  g_test_add_func("/app/dbus-connection-guidance", test_dbus_connection_error_guidance);
  g_test_add_func("/app/live-finger-presence", test_finger_present_property_signal);
  int result = g_test_run();
  g_rmdir(test_config);
  return result;
}
