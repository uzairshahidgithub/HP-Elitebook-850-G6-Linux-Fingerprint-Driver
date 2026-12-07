#pragma once

#include <glib.h>
#include <gio/gio.h>
#include <gusb.h>
#include <stdint.h>
#include <stddef.h>

#define SYNA_EP_CMD_OUT  0x01
#define SYNA_EP_CMD_IN   0x81
#define SYNA_EP_FRAME_IN 0x82
#define SYNA_EP_INT_IN   0x83

#define SYNA_USB_TIMEOUT_MS       5000
#define SYNA_USB_FRAME_TIMEOUT_MS 10000
#define SYNA_USB_INT_POLL_MS      250

typedef struct {
  GUsbDevice *udev;
  GMutex      io_lock;
  gboolean    opened_by_us;
  gboolean    claimed;
} SynaUsb;

void syna_usb_init(SynaUsb *usb, GUsbDevice *udev);
void syna_usb_clear(SynaUsb *usb);

gboolean syna_usb_open_interface(SynaUsb *usb, gboolean allow_reset, GError **error);
void     syna_usb_close_interface(SynaUsb *usb);
gboolean syna_usb_reset_device(SynaUsb *usb, GError **error);

gboolean syna_usb_cmd(SynaUsb *usb,
                      const uint8_t *out_buf, size_t out_len,
                      uint8_t **in_buf, size_t *in_len,
                      GCancellable *cancellable,
                      GError **error);

gboolean syna_usb_read_frame(SynaUsb *usb,
                             uint8_t **in_buf, size_t *in_len,
                             GCancellable *cancellable,
                             GError **error);

gboolean syna_usb_wait_int(SynaUsb *usb,
                           uint8_t *out_buf, size_t max_len,
                           size_t *out_len,
                           GCancellable *cancellable,
                           GError **error);

void     syna_usb_drain_int(SynaUsb *usb, guint timeout_ms);

gboolean syna_usb_ctrl_get_tls_state(SynaUsb *usb, uint8_t *state_out,
                                     size_t state_len, GError **error);

uint16_t syna_rsp_status(const uint8_t *rsp, size_t len);
gboolean syna_check_status(const uint8_t *rsp, size_t len, const char *ctx, GError **error);
