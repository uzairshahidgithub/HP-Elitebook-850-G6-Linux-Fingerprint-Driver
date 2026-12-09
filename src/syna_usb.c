#define FP_COMPONENT "synaptics-hp-tod"

#include "syna_usb.h"
#include <fpi-log.h>
#include <fpi-device.h>
#include <string.h>

void
syna_usb_init(SynaUsb *usb, GUsbDevice *udev)
{
  memset(usb, 0, sizeof(*usb));
  usb->udev = udev ? g_object_ref(udev) : NULL;
  g_mutex_init(&usb->io_lock);
}

void
syna_usb_clear(SynaUsb *usb)
{
  syna_usb_close_interface(usb);
  g_clear_object(&usb->udev);
  g_mutex_clear(&usb->io_lock);
}

gboolean
syna_usb_open_interface(SynaUsb *usb, gboolean allow_reset, GError **error)
{
  g_autoptr(GError) local_err = NULL;

  if (!usb->udev) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "No GUsbDevice");
    return FALSE;
  }

  if (usb->claimed)
    return TRUE;

  for (int attempt = 0; attempt < 3; attempt++) {
    g_clear_error(&local_err);
    if (g_usb_device_open(usb->udev, &local_err)) {
      usb->opened_by_us = TRUE;
      break;
    }
    if (g_error_matches(local_err, G_USB_DEVICE_ERROR, G_USB_DEVICE_ERROR_ALREADY_OPEN)) {
      g_clear_error(&local_err);
      if (usb->opened_by_us) {
        fp_dbg("USB handle for %04x:%04x is already open by this driver; reusing it",
               g_usb_device_get_vid(usb->udev), g_usb_device_get_pid(usb->udev));
      } else {
        /* libfprint owns the GUsbDevice lifetime for an FpDevice. Borrow its
         * already-open handle; closing/reopening it here makes libfprint's
         * later close fail with G_USB_DEVICE_ERROR_NOT_OPEN. */
        fp_dbg("USB handle for %04x:%04x is already open by libfprint; borrowing it",
               g_usb_device_get_vid(usb->udev), g_usb_device_get_pid(usb->udev));
      }
      /* Keep opened_by_us false for a borrowed handle so cleanup only
       * releases our interface claim and leaves the device open for libfprint. */
      break;
    }
    if (attempt < 2 &&
        g_error_matches(local_err, G_USB_DEVICE_ERROR, G_USB_DEVICE_ERROR_BUSY)) {
      g_usleep(100000);
      continue;
    }
    g_propagate_error(error, g_steal_pointer(&local_err));
    return FALSE;
  }

  /* Ensure configuration 1 is selected if unconfigured */
  gint cfg = g_usb_device_get_configuration(usb->udev, &local_err);
  if (local_err) {
    fp_dbg("get_configuration: %s", local_err->message);
    g_clear_error(&local_err);
  }
  if (cfg <= 0) {
    if (!g_usb_device_set_configuration(usb->udev, 1, &local_err)) {
      fp_warn("set_configuration(1) failed: %s", local_err ? local_err->message : "unknown");
      g_clear_error(&local_err);
      if (allow_reset) {
        g_usb_device_reset(usb->udev, &local_err);
        g_clear_error(&local_err);
        g_usleep(300000);
        if (!g_usb_device_set_configuration(usb->udev, 1, error)) {
          if (usb->opened_by_us) {
            g_usb_device_close(usb->udev, NULL);
            usb->opened_by_us = FALSE;
          }
          return FALSE;
        }
      }
    }
  }

  for (int attempt = 0; attempt < 3; attempt++) {
    g_clear_error(&local_err);
    if (g_usb_device_claim_interface(usb->udev, 0,
                                     G_USB_DEVICE_CLAIM_INTERFACE_NONE,
                                     &local_err)) {
      usb->claimed = TRUE;
      return TRUE;
    }
    if (attempt < 2 &&
        g_error_matches(local_err, G_USB_DEVICE_ERROR, G_USB_DEVICE_ERROR_BUSY)) {
      g_usleep(100000);
      continue;
    }
    if (usb->opened_by_us) {
      g_usb_device_close(usb->udev, NULL);
      usb->opened_by_us = FALSE;
    }
    g_propagate_error(error, g_steal_pointer(&local_err));
    return FALSE;
  }

  return FALSE;
}

void
syna_usb_close_interface(SynaUsb *usb)
{
  if (usb->udev && usb->claimed) {
    g_autoptr(GError) err = NULL;
    if (!g_usb_device_release_interface(usb->udev, 0, G_USB_DEVICE_CLAIM_INTERFACE_NONE, &err))
      fp_dbg("release_interface: %s", err ? err->message : "");
    usb->claimed = FALSE;
  }
  if (usb->udev && usb->opened_by_us) {
    g_autoptr(GError) err = NULL;
    if (!g_usb_device_close(usb->udev, &err))
      fp_dbg("device_close: %s", err ? err->message : "");
    usb->opened_by_us = FALSE;
  }
}

gboolean
syna_usb_reset_device(SynaUsb *usb, GError **error)
{
  if (!usb->udev)
    return FALSE;

  if (usb->claimed) {
    g_autoptr(GError) err = NULL;
    if (!g_usb_device_release_interface(usb->udev, 0, G_USB_DEVICE_CLAIM_INTERFACE_NONE, &err))
      fp_dbg("reset release_interface: %s", err ? err->message : "");
    usb->claimed = FALSE;
  }

  if (!g_usb_device_reset(usb->udev, error))
    return FALSE;
  g_usleep(400000);
  return syna_usb_open_interface(usb, FALSE, error);
}

gboolean
syna_usb_cmd(SynaUsb *usb,
             const uint8_t *out_buf, size_t out_len,
             uint8_t **in_buf, size_t *in_len,
             GCancellable *cancellable,
             GError **error)
{
  gsize actual = 0;
  uint8_t *rx = NULL;

  g_return_val_if_fail(usb != NULL && usb->udev != NULL, FALSE);
  g_return_val_if_fail(out_buf != NULL && out_len > 0, FALSE);

  g_mutex_lock(&usb->io_lock);

  /* GUsb bulk_transfer takes non-const uint8_t * */
  uint8_t *tx_copy = g_memdup2(out_buf, out_len);
  gboolean ok = g_usb_device_bulk_transfer(usb->udev, SYNA_EP_CMD_OUT,
                                           tx_copy, out_len, &actual,
                                           SYNA_USB_TIMEOUT_MS, cancellable, error);
  g_free(tx_copy);
  if (!ok) {
    g_mutex_unlock(&usb->io_lock);
    return FALSE;
  }

  rx = g_malloc(100 * 1024);
  actual = 0;
  ok = g_usb_device_bulk_transfer(usb->udev, SYNA_EP_CMD_IN,
                                  rx, 100 * 1024, &actual,
                                  SYNA_USB_TIMEOUT_MS, cancellable, error);
  g_mutex_unlock(&usb->io_lock);

  if (!ok) {
    g_free(rx);
    return FALSE;
  }

  if (in_buf) {
    *in_buf = g_realloc(rx, actual > 0 ? actual : 1);
  } else {
    g_free(rx);
  }
  if (in_len)
    *in_len = actual;

  return TRUE;
}

gboolean
syna_usb_read_frame(SynaUsb *usb,
                    uint8_t **in_buf, size_t *in_len,
                    GCancellable *cancellable,
                    GError **error)
{
  gsize actual = 0;
  const size_t cap = 1024 * 1024;
  uint8_t *rx = g_malloc(cap);

  gboolean ok = g_usb_device_bulk_transfer(usb->udev, SYNA_EP_FRAME_IN,
                                           rx, cap, &actual,
                                           SYNA_USB_FRAME_TIMEOUT_MS,
                                           cancellable, error);
  if (!ok) {
    g_free(rx);
    return FALSE;
  }

  if (in_buf)
    *in_buf = g_realloc(rx, actual > 0 ? actual : 1);
  else
    g_free(rx);

  if (in_len)
    *in_len = actual;

  return TRUE;
}

gboolean
syna_usb_wait_int(SynaUsb *usb,
                  uint8_t *out_buf, size_t max_len,
                  size_t *out_len,
                  GCancellable *cancellable,
                  GError **error)
{
  while (TRUE) {
    g_autoptr(GError) local_err = NULL;
    gsize actual = 0;

    if (cancellable && g_cancellable_is_cancelled(cancellable)) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Operation cancelled");
      return FALSE;
    }

    if (g_usb_device_interrupt_transfer(usb->udev, SYNA_EP_INT_IN,
                                        out_buf, max_len, &actual,
                                        SYNA_USB_INT_POLL_MS,
                                        cancellable, &local_err)) {
      if (out_len)
        *out_len = actual;
      return TRUE;
    }

    if (g_error_matches(local_err, G_USB_DEVICE_ERROR, G_USB_DEVICE_ERROR_TIMED_OUT))
      continue;

    g_propagate_error(error, g_steal_pointer(&local_err));
    return FALSE;
  }
}

void
syna_usb_drain_int(SynaUsb *usb, guint timeout_ms)
{
  uint8_t buf[1024];
  gsize actual = 0;

  if (!usb || !usb->udev || !usb->claimed)
    return;

  while (g_usb_device_interrupt_transfer(usb->udev, SYNA_EP_INT_IN,
                                         buf, sizeof(buf), &actual,
                                         timeout_ms, NULL, NULL)) {
    /* First drain waits up to timeout_ms; subsequent draining only clears queued packets. */
    timeout_ms = 20;
  }
}

gboolean
syna_usb_ctrl_get_tls_state(SynaUsb *usb, uint8_t *state_out,
                            size_t state_len, GError **error)
{
  gsize actual = 0;
  return g_usb_device_control_transfer(usb->udev,
                                       G_USB_DEVICE_DIRECTION_DEVICE_TO_HOST,
                                       G_USB_DEVICE_REQUEST_TYPE_VENDOR,
                                       G_USB_DEVICE_RECIPIENT_DEVICE,
                                       0x14, 0, 0,
                                       state_out, state_len, &actual,
                                       SYNA_USB_TIMEOUT_MS, NULL, error);
}

uint16_t
syna_rsp_status(const uint8_t *rsp, size_t len)
{
  if (!rsp || len < 2)
    return 0xffff;
  return (uint16_t)(rsp[0] | ((uint16_t)rsp[1] << 8));
}

gboolean
syna_check_status(const uint8_t *rsp, size_t len, const char *ctx, GError **error)
{
  uint16_t st = syna_rsp_status(rsp, len);
  if (st == 0)
    return TRUE;
  fp_warn("%s returned sensor status 0x%04x (response length %zu)",
          ctx ? ctx : "Command", st, len);
  g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
              "%s failed with sensor status 0x%04x", ctx ? ctx : "Command", st);
  return FALSE;
}
