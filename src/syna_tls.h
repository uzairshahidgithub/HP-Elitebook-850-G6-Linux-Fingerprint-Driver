#pragma once

#include "syna_usb.h"
#include <openssl/evp.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
  SynaUsb  *usb;
  gboolean  secure_rx;
  gboolean  secure_tx;

  uint8_t   psk_enc_key[32];
  uint8_t   psk_val_key[32];

  uint8_t   client_random[32];
  uint8_t   server_random[32];
  uint8_t   master_secret[48];

  uint8_t   sign_key[32];
  uint8_t   val_key[32];
  uint8_t   enc_key[32];
  uint8_t   dec_key[32];

  EVP_MD_CTX *hs_hash;

  uint8_t  *tls_cert;
  size_t    tls_cert_len;
  uint8_t  *priv_blob;
  size_t    priv_blob_len;
  uint8_t  *ecdh_blob;
  size_t    ecdh_blob_len;

  EVP_PKEY *priv_key;
  EVP_PKEY *ecdh_q;
  EVP_PKEY *session_key;
} SynaTls;

void syna_tls_init(SynaTls *tls, SynaUsb *usb);
void syna_tls_clear(SynaTls *tls);
void syna_tls_reset(SynaTls *tls);

gboolean syna_tls_parse_flash(SynaTls *tls, const uint8_t *buf, size_t len, GError **error);
gboolean syna_tls_build_flash(SynaTls *tls, uint8_t **out_buf, size_t *out_len, GError **error);

gboolean syna_tls_open(SynaTls *tls, GCancellable *cancellable, GError **error);
gboolean syna_tls_cmd(SynaTls *tls,
                      const uint8_t *cmd, size_t cmd_len,
                      uint8_t **rsp, size_t *rsp_len,
                      GCancellable *cancellable,
                      GError **error);

/* Helpers needed by factory flash provisioning */
void syna_tls_prf(const uint8_t *secret, size_t secret_len,
                  const uint8_t *seed, size_t seed_len,
                  uint8_t *out, size_t out_len);
gboolean syna_tls_handle_ecdh_blob(SynaTls *tls, const uint8_t *body, size_t len, GError **error);
gboolean syna_tls_handle_priv_blob(SynaTls *tls, const uint8_t *body, size_t len, GError **error);
gboolean syna_tls_encrypt_priv_key(SynaTls *tls, const uint8_t x_be[32], const uint8_t y_be[32],
                                   const uint8_t d_be[32], uint8_t **out, size_t *out_len,
                                   GError **error);
gboolean syna_tls_make_hs_cert(const uint8_t x_be[32], const uint8_t y_be[32],
                               uint8_t **out, size_t *out_len, GError **error);
void syna_tls_get_crt_hardcoded(const uint8_t **out, size_t *out_len);
