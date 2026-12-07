#define FP_COMPONENT "synaptics-hp-tod"

#include "syna_tls.h"
#include <fpi-log.h>
#include <fpi-device.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <string.h>

static const uint8_t password_hardcoded[32] = {
  0x71, 0x7c, 0xd7, 0x2d, 0x09, 0x62, 0xbc, 0x4a, 0x28, 0x46, 0x13, 0x8d, 0xbb, 0x2c, 0x24, 0x19,
  0x25, 0x12, 0xa7, 0x64, 0x07, 0x06, 0x5f, 0x38, 0x38, 0x46, 0x13, 0x9d, 0x4b, 0xec, 0x20, 0x33
};

static const uint8_t gwk_sign_hardcoded[32] = {
  0x3a, 0x4c, 0x76, 0xb7, 0x6a, 0x97, 0x98, 0x1d, 0x12, 0x74, 0x24, 0x7e, 0x16, 0x66, 0x10, 0xe7,
  0x7f, 0x4d, 0x9c, 0x9d, 0x07, 0xd3, 0xc7, 0x28, 0xe5, 0x32, 0x91, 0x6b, 0xdd, 0x28, 0xb4, 0x54
};

static const uint8_t fwpub_x_be[32] = {
  0xf7, 0x27, 0x65, 0x3b, 0x4e, 0x16, 0xce, 0x06, 0x65, 0xa6, 0x89, 0x4d, 0x7f, 0x3a, 0x30, 0xd7,
  0xd0, 0xa0, 0xbe, 0x31, 0x0d, 0x12, 0x92, 0xa7, 0x43, 0x67, 0x1f, 0xdf, 0x69, 0xf6, 0xa8, 0xd3
};

static const uint8_t fwpub_y_be[32] = {
  0xa8, 0x55, 0x38, 0xf8, 0xb6, 0xbe, 0xc5, 0x0d, 0x6e, 0xef, 0x8b, 0xd5, 0xf4, 0xd0, 0x7a, 0x88,
  0x62, 0x43, 0xc5, 0x8b, 0x23, 0x93, 0x94, 0x8d, 0xf7, 0x61, 0xa8, 0x47, 0x21, 0xa6, 0xca, 0x94
};

static const uint8_t crt_hardcoded[] = {
  0x17, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xfc, 0xff, 0xff, 0xff,
  0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x60, 0xd2, 0x27,
  0x3e, 0x3c, 0xce, 0x3b, 0xf6, 0xb0, 0x53, 0xcc, 0xb0, 0x06, 0x1d, 0x65, 0xbc, 0x86, 0x98, 0x76,
  0x55, 0xbd, 0xeb, 0xb3, 0xe7, 0x93, 0x3a, 0xaa, 0xd8, 0x35, 0xc6, 0x5a, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x09, 0x6c, 0x29, 0x8d, 0x84, 0x53, 0x9a, 0x1f, 0x4a, 0x03, 0x3e, 0xb2, 0xd8, 0x17, 0xd0, 0x37,
  0x7f, 0x24, 0x0a, 0x46, 0x3e, 0x5e, 0x6b, 0xcf, 0x84, 0x74, 0x22, 0xce, 0x1f, 0x2d, 0x11, 0x76,
  0xb0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x55, 0x1b, 0xf3, 0x76, 0x84, 0x0b, 0x6c,
  0xbc, 0xe5, 0xe3, 0x16, 0xb5, 0x73, 0x3c, 0xe2, 0xb1, 0x69, 0xe0, 0xf7, 0xc4, 0xae, 0xbe, 0x78,
  0xe9, 0xb7, 0xf1, 0xaf, 0xee, 0x24, 0x2e, 0x34, 0xf0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x51, 0x25, 0x63, 0xfc, 0xc2, 0xca, 0xb9, 0xf3, 0x84, 0x9e, 0x17, 0xa7, 0xad, 0xfa, 0xe6,
  0xbc, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
  0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
  0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static void
reverse_copy(uint8_t *dst, const uint8_t *src, size_t n)
{
  for (size_t i = 0; i < n; i++)
    dst[i] = src[n - 1 - i];
}

static gboolean
hmac_sha256(const uint8_t *key, size_t key_len,
            const uint8_t *data, size_t data_len,
            uint8_t out[32])
{
  size_t out_len = 32;
  return EVP_Q_mac(NULL, "HMAC", NULL, "SHA256", NULL,
                   key, key_len, data, data_len, out, 32, &out_len) != NULL;
}

void
syna_tls_prf(const uint8_t *secret, size_t secret_len,
             const uint8_t *seed, size_t seed_len,
             uint8_t *out, size_t out_len)
{
  uint8_t a[32];
  uint8_t *buf = g_malloc(32 + seed_len);
  size_t pos = 0;

  hmac_sha256(secret, secret_len, seed, seed_len, a);
  while (pos < out_len) {
    uint8_t digest[32];
    memcpy(buf, a, 32);
    memcpy(buf + 32, seed, seed_len);
    hmac_sha256(secret, secret_len, buf, 32 + seed_len, digest);

    size_t copy = MIN(32, out_len - pos);
    memcpy(out + pos, digest, copy);
    pos += copy;

    if (pos < out_len) {
      uint8_t next_a[32];
      hmac_sha256(secret, secret_len, a, 32, next_a);
      memcpy(a, next_a, 32);
    }
  }
  g_free(buf);
}

static EVP_PKEY *
pkey_from_pub_be(const uint8_t x_be[32], const uint8_t y_be[32])
{
  uint8_t oct[65];
  oct[0] = 0x04;
  memcpy(oct + 1, x_be, 32);
  memcpy(oct + 33, y_be, 32);

  OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
  OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
  OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, oct, sizeof(oct));
  OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
  OSSL_PARAM_BLD_free(bld);

  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
  EVP_PKEY *pkey = NULL;
  if (ctx) {
    if (EVP_PKEY_fromdata_init(ctx) == 1)
      EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_PUBLIC_KEY, params);
    EVP_PKEY_CTX_free(ctx);
  }
  OSSL_PARAM_free(params);
  return pkey;
}

static EVP_PKEY *
pkey_from_priv_be(const uint8_t d_be[32])
{
  BIGNUM *d_bn = BN_bin2bn(d_be, 32, NULL);
  EC_GROUP *grp = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
  EC_POINT *pub_pt = EC_POINT_new(grp);
  uint8_t pub_oct[65];
  size_t pub_len = 0;
  EVP_PKEY *pkey = NULL;

  if (d_bn && grp && pub_pt && EC_POINT_mul(grp, pub_pt, d_bn, NULL, NULL, NULL) == 1) {
    pub_len = EC_POINT_point2oct(grp, pub_pt, POINT_CONVERSION_UNCOMPRESSED,
                                 pub_oct, sizeof(pub_oct), NULL);
    if (pub_len == 65) {
      OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
      OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
      OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_PRIV_KEY, d_bn);
      OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub_oct, pub_len);
      OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
      OSSL_PARAM_BLD_free(bld);

      EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
      if (ctx) {
        if (EVP_PKEY_fromdata_init(ctx) == 1)
          EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_KEYPAIR, params);
        EVP_PKEY_CTX_free(ctx);
      }
      OSSL_PARAM_free(params);
    }
  }

  EC_POINT_free(pub_pt);
  EC_GROUP_free(grp);
  BN_clear_free(d_bn);
  return pkey;
}

static void
read_dmi_field(const char *path, const char *fallback, char *out, size_t max_len)
{
  FILE *f = fopen(path, "r");
  if (f) {
    if (fgets(out, (int)max_len, f)) {
      size_t l = strlen(out);
      while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r' || out[l - 1] == ' '))
        out[--l] = '\0';
      fclose(f);
      return;
    }
    fclose(f);
  }
  g_strlcpy(out, fallback, max_len);
}

void
syna_tls_init(SynaTls *tls, SynaUsb *usb)
{
  memset(tls, 0, sizeof(*tls));
  tls->usb = usb;

  char prod_name[256];
  char prod_serial[256];
  read_dmi_field("/sys/class/dmi/id/product_name", "VirtualBox", prod_name, sizeof(prod_name));
  read_dmi_field("/sys/class/dmi/id/product_serial", "0", prod_serial, sizeof(prod_serial));

  size_t pn_len = strlen(prod_name);
  size_t ps_len = strlen(prod_serial);
  size_t seed1_len = 3 + pn_len + 1 + ps_len + 1;
  uint8_t *seed1 = g_malloc(seed1_len);
  memcpy(seed1, "GWK", 3);
  memcpy(seed1 + 3, prod_name, pn_len + 1);
  memcpy(seed1 + 3 + pn_len + 1, prod_serial, ps_len + 1);

  syna_tls_prf(password_hardcoded, sizeof(password_hardcoded),
               seed1, seed1_len, tls->psk_enc_key, 32);
  g_free(seed1);

  uint8_t seed2[8 + 32];
  memcpy(seed2, "GWK_SIGN", 8);
  memcpy(seed2 + 8, gwk_sign_hardcoded, 32);
  syna_tls_prf(tls->psk_enc_key, 32, seed2, sizeof(seed2), tls->psk_val_key, 32);
}

void
syna_tls_reset(SynaTls *tls)
{
  tls->secure_rx = FALSE;
  tls->secure_tx = FALSE;
  if (tls->hs_hash) {
    EVP_MD_CTX_free(tls->hs_hash);
    tls->hs_hash = NULL;
  }
  if (tls->session_key) {
    EVP_PKEY_free(tls->session_key);
    tls->session_key = NULL;
  }
}

void
syna_tls_clear(SynaTls *tls)
{
  syna_tls_reset(tls);
  g_clear_pointer(&tls->tls_cert, g_free);
  g_clear_pointer(&tls->priv_blob, g_free);
  g_clear_pointer(&tls->ecdh_blob, g_free);
  if (tls->priv_key) {
    EVP_PKEY_free(tls->priv_key);
    tls->priv_key = NULL;
  }
  if (tls->ecdh_q) {
    EVP_PKEY_free(tls->ecdh_q);
    tls->ecdh_q = NULL;
  }
}

gboolean
syna_tls_handle_ecdh_blob(SynaTls *tls, const uint8_t *body, size_t len, GError **error)
{
  if (len < 0x94) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "ECDH blob too short (%zu)", len);
    return FALSE;
  }

  g_free(tls->ecdh_blob);
  tls->ecdh_blob = g_memdup2(body, len);
  tls->ecdh_blob_len = len;

  const uint8_t *key = body;
  const uint8_t *sig_hdr = body + 0x90;
  uint32_t sig_len = (uint32_t)sig_hdr[0] | ((uint32_t)sig_hdr[1] << 8) |
                     ((uint32_t)sig_hdr[2] << 16) | ((uint32_t)sig_hdr[3] << 24);
  if (0x94 + sig_len > len) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "ECDH signature length invalid");
    return FALSE;
  }

  uint8_t x_be[32], y_be[32];
  reverse_copy(x_be, key + 0x08, 32);
  reverse_copy(y_be, key + 0x4c, 32);

  EVP_PKEY *q = pkey_from_pub_be(x_be, y_be);
  if (!q) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid sensor ECDH public key");
    return FALSE;
  }

  EVP_PKEY *fwpub = pkey_from_pub_be(fwpub_x_be, fwpub_y_be);
  EVP_MD_CTX *mctx = EVP_MD_CTX_new();
  gboolean verified = FALSE;
  if (fwpub && mctx &&
      EVP_DigestVerifyInit(mctx, NULL, EVP_sha256(), NULL, fwpub) == 1 &&
      EVP_DigestVerify(mctx, sig_hdr + 4, sig_len, key, 0x90) == 1) {
    verified = TRUE;
  }
  EVP_MD_CTX_free(mctx);
  if (fwpub)
    EVP_PKEY_free(fwpub);

  if (!verified) {
    EVP_PKEY_free(q);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_UNTRUSTED,
                "Sensor ECDH signature verification failed");
    return FALSE;
  }

  if (tls->ecdh_q)
    EVP_PKEY_free(tls->ecdh_q);
  tls->ecdh_q = q;
  return TRUE;
}

gboolean
syna_tls_handle_priv_blob(SynaTls *tls, const uint8_t *body, size_t len, GError **error)
{
  if (len < 1 + 16 + 16 + 32 || body[0] != 2) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid private key blob");
    return FALSE;
  }

  g_free(tls->priv_blob);
  tls->priv_blob = g_memdup2(body, len);
  tls->priv_blob_len = len;

  const uint8_t *c = body + 1;
  size_t c_len = len - 1 - 32;
  const uint8_t *hs = body + len - 32;

  uint8_t sig[32];
  if (!hmac_sha256(tls->psk_val_key, 32, c, c_len, sig) ||
      CRYPTO_memcmp(sig, hs, 32) != 0) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_UNTRUSTED,
                "Pairing signature verification failed (sensor paired to another host/OS)");
    return FALSE;
  }

  if (c_len <= 16 || ((c_len - 16) % 16) != 0) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid encrypted privkey size");
    return FALSE;
  }

  const uint8_t *iv = c;
  const uint8_t *ct = c + 16;
  size_t ct_len = c_len - 16;

  uint8_t *pt = g_malloc(ct_len + 16);
  int outl1 = 0, outl2 = 0;
  EVP_CIPHER_CTX *cctx = EVP_CIPHER_CTX_new();
  gboolean dec_ok = FALSE;
  if (cctx &&
      EVP_DecryptInit_ex(cctx, EVP_aes_256_cbc(), NULL, tls->psk_enc_key, iv) == 1 &&
      EVP_CIPHER_CTX_set_padding(cctx, 0) == 1 &&
      EVP_DecryptUpdate(cctx, pt, &outl1, ct, (int)ct_len) == 1 &&
      EVP_DecryptFinal_ex(cctx, pt + outl1, &outl2) == 1) {
    dec_ok = TRUE;
  }
  EVP_CIPHER_CTX_free(cctx);

  size_t pt_len = (size_t)(outl1 + outl2);
  if (!dec_ok || pt_len < 96) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Failed to decrypt host privkey");
    return FALSE;
  }

  uint8_t pad_val = pt[pt_len - 1];
  if (pad_val == 0 || pad_val > 16 || pt_len - pad_val < 96) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid PKCS7 padding in privkey");
    return FALSE;
  }

  uint8_t d_be[32];
  reverse_copy(d_be, pt + 64, 32);
  memset(pt, 0, pt_len);
  g_free(pt);

  EVP_PKEY *pk = pkey_from_priv_be(d_be);
  memset(d_be, 0, sizeof(d_be));
  if (!pk) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid EC private key");
    return FALSE;
  }

  if (tls->priv_key)
    EVP_PKEY_free(tls->priv_key);
  tls->priv_key = pk;
  return TRUE;
}

gboolean
syna_tls_parse_flash(SynaTls *tls, const uint8_t *buf, size_t len, GError **error)
{
  size_t off = 0;
  while (off + 4 <= len) {
    uint16_t id = (uint16_t)(buf[off] | ((uint16_t)buf[off + 1] << 8));
    uint16_t sz = (uint16_t)(buf[off + 2] | ((uint16_t)buf[off + 3] << 8));
    off += 4;
    if (id == 0xffff)
      break;
    if (off + 32 + sz > len) {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated TLS flash block");
      return FALSE;
    }
    const uint8_t *hs = buf + off;
    const uint8_t *body = buf + off + 32;
    off += 32 + sz;

    uint8_t digest[32];
    SHA256(body, sz, digest);
    if (memcmp(digest, hs, 32) != 0) {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                  "TLS flash block 0x%04x SHA256 mismatch", id);
      return FALSE;
    }

    if (id == 4) {
      if (!syna_tls_handle_priv_blob(tls, body, sz, error))
        return FALSE;
    } else if (id == 6) {
      if (!syna_tls_handle_ecdh_blob(tls, body, sz, error))
        return FALSE;
    } else if (id == 3) {
      g_free(tls->tls_cert);
      tls->tls_cert = g_memdup2(body, sz);
      tls->tls_cert_len = sz;
    }
  }

  if (!tls->priv_key || !tls->ecdh_q || !tls->tls_cert) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                "Missing pairing material in sensor flash partition 1");
    return FALSE;
  }
  return TRUE;
}

static void
append_tls_flash_block(GByteArray *arr, uint16_t id, const uint8_t *body, uint16_t sz)
{
  uint8_t hdr[4] = {
    (uint8_t)(id & 0xff), (uint8_t)(id >> 8),
    (uint8_t)(sz & 0xff), (uint8_t)(sz >> 8)
  };
  uint8_t digest[32];
  SHA256(body, sz, digest);
  g_byte_array_append(arr, hdr, 4);
  g_byte_array_append(arr, digest, 32);
  g_byte_array_append(arr, body, sz);
}

gboolean
syna_tls_build_flash(SynaTls *tls, uint8_t **out_buf, size_t *out_len, GError **error)
{
  if (!tls->priv_blob || !tls->tls_cert || !tls->ecdh_blob) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Missing blobs for TLS flash");
    return FALSE;
  }

  GByteArray *arr = g_byte_array_sized_new(0x1000);
  uint8_t zero1 = 0;
  uint8_t zeros256[256];
  memset(zeros256, 0, sizeof(zeros256));

  append_tls_flash_block(arr, 0, &zero1, 1);
  append_tls_flash_block(arr, 4, tls->priv_blob, (uint16_t)tls->priv_blob_len);
  append_tls_flash_block(arr, 3, tls->tls_cert, (uint16_t)tls->tls_cert_len);
  append_tls_flash_block(arr, 5, crt_hardcoded, sizeof(crt_hardcoded));
  append_tls_flash_block(arr, 1, zeros256, sizeof(zeros256));
  append_tls_flash_block(arr, 2, zeros256, sizeof(zeros256));
  append_tls_flash_block(arr, 6, tls->ecdh_blob, (uint16_t)tls->ecdh_blob_len);

  if (arr->len < 0x1000) {
    size_t pad = 0x1000 - arr->len;
    uint8_t *ff = g_malloc(pad);
    memset(ff, 0xff, pad);
    g_byte_array_append(arr, ff, (guint)pad);
    g_free(ff);
  }

  *out_len = arr->len;
  *out_buf = g_byte_array_free(arr, FALSE);
  return TRUE;
}

static void
update_neg(SynaTls *tls, const uint8_t *data, size_t len)
{
  if (tls->hs_hash)
    EVP_DigestUpdate(tls->hs_hash, data, len);
}

static void
digest_neg_copy(SynaTls *tls, uint8_t out[32])
{
  EVP_MD_CTX *copy = EVP_MD_CTX_new();
  unsigned int out_len = 32;
  EVP_MD_CTX_copy_ex(copy, tls->hs_hash);
  EVP_DigestFinal_ex(copy, out, &out_len);
  EVP_MD_CTX_free(copy);
}

static void
wrap_neg_hdr(SynaTls *tls, GByteArray *out, uint8_t type, const uint8_t *body, size_t len)
{
  uint8_t hdr[4] = {
    type,
    (uint8_t)((len >> 16) & 0xff),
    (uint8_t)((len >> 8) & 0xff),
    (uint8_t)(len & 0xff)
  };
  g_byte_array_append(out, hdr, 4);
  if (len > 0)
    g_byte_array_append(out, body, (guint)len);

  update_neg(tls, hdr, 4);
  if (len > 0)
    update_neg(tls, body, len);
}

static void
append_tls_record(GByteArray *out, uint8_t content_type, const uint8_t *payload, size_t len)
{
  uint8_t hdr[5] = {
    content_type, 0x03, 0x03,
    (uint8_t)((len >> 8) & 0xff),
    (uint8_t)(len & 0xff)
  };
  g_byte_array_append(out, hdr, 5);
  g_byte_array_append(out, payload, (guint)len);
}

static gboolean
tls_sign_and_encrypt(SynaTls *tls, uint8_t rec_type,
                     const uint8_t *pt, size_t pt_len,
                     uint8_t **out_rec, size_t *out_rec_len,
                     GError **error)
{
  /* 1. MAC over header (type, 0x03, 0x03, len_be) + pt */
  uint8_t *mac_in = g_malloc(5 + pt_len);
  mac_in[0] = rec_type;
  mac_in[1] = 0x03;
  mac_in[2] = 0x03;
  mac_in[3] = (uint8_t)((pt_len >> 8) & 0xff);
  mac_in[4] = (uint8_t)(pt_len & 0xff);
  if (pt_len > 0)
    memcpy(mac_in + 5, pt, pt_len);

  uint8_t sig[32];
  if (!hmac_sha256(tls->sign_key, 32, mac_in, 5 + pt_len, sig)) {
    g_free(mac_in);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "HMAC failed");
    return FALSE;
  }
  g_free(mac_in);

  /* 2. TLS CBC pad: pad_len = 16 - (raw_len % 16), fill with (pad_len - 1) */
  size_t raw_len = pt_len + 32;
  size_t pad_len = 16 - (raw_len % 16);
  size_t padded_len = raw_len + pad_len;

  uint8_t *plain = g_malloc(padded_len);
  if (pt_len > 0)
    memcpy(plain, pt, pt_len);
  memcpy(plain + pt_len, sig, 32);
  memset(plain + raw_len, (int)(pad_len - 1), pad_len);

  uint8_t iv[16];
  if (RAND_bytes(iv, sizeof(iv)) != 1) {
    g_free(plain);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "RAND_bytes failed");
    return FALSE;
  }

  uint8_t *rec = g_malloc(5 + 16 + padded_len);
  size_t rec_payload_len = 16 + padded_len;
  rec[0] = rec_type;
  rec[1] = 0x03;
  rec[2] = 0x03;
  rec[3] = (uint8_t)((rec_payload_len >> 8) & 0xff);
  rec[4] = (uint8_t)(rec_payload_len & 0xff);
  memcpy(rec + 5, iv, 16);

  EVP_CIPHER_CTX *cctx = EVP_CIPHER_CTX_new();
  int outl1 = 0, outl2 = 0;
  gboolean enc_ok = FALSE;
  if (cctx &&
      EVP_EncryptInit_ex(cctx, EVP_aes_256_cbc(), NULL, tls->enc_key, iv) == 1 &&
      EVP_CIPHER_CTX_set_padding(cctx, 0) == 1 &&
      EVP_EncryptUpdate(cctx, rec + 5 + 16, &outl1, plain, (int)padded_len) == 1 &&
      EVP_EncryptFinal_ex(cctx, rec + 5 + 16 + outl1, &outl2) == 1) {
    enc_ok = TRUE;
  }
  EVP_CIPHER_CTX_free(cctx);
  memset(plain, 0, padded_len);
  g_free(plain);

  if (!enc_ok) {
    g_free(rec);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "AES-256-CBC encrypt failed");
    return FALSE;
  }

  *out_rec = rec;
  *out_rec_len = 5 + rec_payload_len;
  return TRUE;
}

static gboolean
tls_decrypt_and_verify(SynaTls *tls, uint8_t rec_type,
                       const uint8_t *pkt, size_t pkt_len,
                       uint8_t **out_pt, size_t *out_pt_len,
                       GError **error)
{
  if (pkt_len < 16 + 16 || ((pkt_len - 16) % 16) != 0) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid TLS CBC record length");
    return FALSE;
  }

  const uint8_t *iv = pkt;
  const uint8_t *ct = pkt + 16;
  size_t ct_len = pkt_len - 16;

  uint8_t *pt = g_malloc(ct_len);
  int outl1 = 0, outl2 = 0;
  EVP_CIPHER_CTX *cctx = EVP_CIPHER_CTX_new();
  gboolean ok = FALSE;
  if (cctx &&
      EVP_DecryptInit_ex(cctx, EVP_aes_256_cbc(), NULL, tls->dec_key, iv) == 1 &&
      EVP_CIPHER_CTX_set_padding(cctx, 0) == 1 &&
      EVP_DecryptUpdate(cctx, pt, &outl1, ct, (int)ct_len) == 1 &&
      EVP_DecryptFinal_ex(cctx, pt + outl1, &outl2) == 1) {
    ok = TRUE;
  }
  EVP_CIPHER_CTX_free(cctx);

  size_t dec_len = (size_t)(outl1 + outl2);
  if (!ok || dec_len < 33) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "AES-256-CBC decrypt failed");
    return FALSE;
  }

  size_t pad_byte = pt[dec_len - 1];
  if (pad_byte + 1 > dec_len - 32) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid TLS CBC padding");
    return FALSE;
  }

  size_t raw_len = dec_len - (pad_byte + 1);
  if (raw_len < 32) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated TLS MAC");
    return FALSE;
  }

  size_t payload_len = raw_len - 32;
  const uint8_t *mac_rx = pt + payload_len;

  uint8_t *mac_in = g_malloc(5 + payload_len);
  mac_in[0] = rec_type;
  mac_in[1] = 0x03;
  mac_in[2] = 0x03;
  mac_in[3] = (uint8_t)((payload_len >> 8) & 0xff);
  mac_in[4] = (uint8_t)(payload_len & 0xff);
  if (payload_len > 0)
    memcpy(mac_in + 5, pt, payload_len);

  uint8_t sig[32];
  ok = hmac_sha256(tls->val_key, 32, mac_in, 5 + payload_len, sig) &&
       CRYPTO_memcmp(sig, mac_rx, 32) == 0;
  g_free(mac_in);

  if (!ok) {
    g_free(pt);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "TLS HMAC verification failed");
    return FALSE;
  }

  *out_pt = pt;
  *out_pt_len = payload_len;
  return TRUE;
}

static gboolean
parse_tls_response(SynaTls *tls, const uint8_t *rsp, size_t rsp_len,
                   GByteArray *app_data_out, GError **error)
{
  size_t off = 0;
  while (off < rsp_len) {
    uint8_t hdr[5] = {0};
    size_t hdr_take = MIN(5, rsp_len - off);
    memcpy(hdr, rsp + off, hdr_take);
    off += hdr_take;

    uint8_t type = hdr[0];
    uint8_t mj = hdr[1], mn = hdr[2];
    uint16_t sz = (uint16_t)(((uint16_t)hdr[3] << 8) | hdr[4]);
    if (mj != 3 || mn != 3) {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                  "Unexpected TLS version %u.%u", mj, mn);
      return FALSE;
    }
    if (off + sz > rsp_len) {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated TLS record");
      return FALSE;
    }
    const uint8_t *pkt = rsp + off;
    off += sz;

    if (type == 0x16) {
      uint8_t *dec = NULL;
      size_t dec_len = 0;
      const uint8_t *hs = pkt;
      size_t hs_len = sz;

      if (tls->secure_rx) {
        if (!tls_decrypt_and_verify(tls, 0x16, pkt, sz, &dec, &dec_len, error))
          return FALSE;
        hs = dec;
        hs_len = dec_len;
      }

      size_t hoff = 0;
      while (hoff < hs_len) {
        uint8_t hhdr[4] = {0};
        size_t ht = MIN(4, hs_len - hoff);
        memcpy(hhdr, hs + hoff, ht);
        hoff += ht;
        uint8_t msg_type = hhdr[0];
        uint32_t msg_len = ((uint32_t)hhdr[1] << 16) | ((uint32_t)hhdr[2] << 8) | hhdr[3];
        if (hoff + msg_len > hs_len) {
          g_free(dec);
          g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Truncated TLS handshake");
          return FALSE;
        }
        const uint8_t *p = hs + hoff;
        hoff += msg_len;

        if (msg_type == 0x02) { /* ServerHello */
          if (msg_len < 38 || p[0] != 0x03 || p[1] != 0x03) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid ServerHello");
            return FALSE;
          }
          memcpy(tls->server_random, p + 2, 32);
          uint8_t sid_len = p[34];
          if ((size_t)35 + sid_len + 3 != msg_len) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Bad ServerHello length");
            return FALSE;
          }
          uint16_t suite = (uint16_t)(((uint16_t)p[35 + sid_len] << 8) | p[35 + sid_len + 1]);
          if (suite != 0xc005) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                        "Unsupported cipher suite 0x%04x", suite);
            return FALSE;
          }
          if (p[35 + sid_len + 2] != 0) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Compression not supported");
            return FALSE;
          }
        } else if (msg_type == 0x0d) { /* CertificateRequest */
          if (msg_len != 4 || p[0] != 0x01 || p[1] != 0x40 || p[2] != 0x00 || p[3] != 0x00) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Unexpected CertRequest");
            return FALSE;
          }
        } else if (msg_type == 0x0e) { /* ServerHelloDone */
          if (msg_len != 0) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Non-empty ServerHelloDone");
            return FALSE;
          }
        } else if (msg_type == 0x14) { /* Finished */
          uint8_t hash32[32], verify_data[12];
          uint8_t seed[15 + 32];
          digest_neg_copy(tls, hash32);
          memcpy(seed, "server finished", 15);
          memcpy(seed + 15, hash32, 32);
          syna_tls_prf(tls->master_secret, 48, seed, sizeof(seed), verify_data, 12);
          if (msg_len != 12 || memcmp(verify_data, p, 12) != 0) {
            g_free(dec);
            g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                        "TLS server finished verification failed");
            return FALSE;
          }
        } else {
          g_free(dec);
          g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                      "Unknown TLS handshake type 0x%02x", msg_type);
          return FALSE;
        }

        update_neg(tls, hhdr, 4);
        if (msg_len > 0)
          update_neg(tls, p, msg_len);
      }
      g_free(dec);
    } else if (type == 0x14) { /* ChangeCipherSpec */
      if (sz != 1 || pkt[0] != 0x01) {
        g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "Invalid ChangeCipherSpec");
        return FALSE;
      }
      tls->secure_rx = TRUE;
    } else if (type == 0x17) { /* ApplicationData */
      if (!tls->secure_rx) {
        g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                    "App data received before TLS established");
        return FALSE;
      }
      uint8_t *pt = NULL;
      size_t pt_len = 0;
      if (!tls_decrypt_and_verify(tls, 0x17, pkt, sz, &pt, &pt_len, error))
        return FALSE;
      if (app_data_out && pt_len > 0)
        g_byte_array_append(app_data_out, pt, (guint)pt_len);
      g_free(pt);
    } else if (type == 0x15) { /* Alert */
      uint8_t level = (sz >= 2) ? pkt[0] : 0;
      uint8_t desc  = (sz >= 2) ? pkt[1] : 0;
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                  "TLS alert from sensor (len=%u, level=%u, desc=%u)", sz, level, desc);
      return FALSE;
    } else {
      g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                  "Unknown TLS content type 0x%02x", type);
      return FALSE;
    }
  }
  return TRUE;
}

gboolean
syna_tls_open(SynaTls *tls, GCancellable *cancellable, GError **error)
{
  syna_tls_reset(tls);

  if (!tls->priv_key || !tls->ecdh_q || !tls->tls_cert) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO,
                "Cannot open TLS without keys/cert");
    return FALSE;
  }

  tls->hs_hash = EVP_MD_CTX_new();
  if (!tls->hs_hash || EVP_DigestInit_ex(tls->hs_hash, EVP_sha256(), NULL) != 1) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "SHA256 init failed");
    return FALSE;
  }

  if (RAND_bytes(tls->client_random, 32) != 1) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "RAND_bytes failed");
    return FALSE;
  }

  /* Build ClientHello */
  static const uint8_t ch_tail[] = {
    0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* session id len=7, 7 zeros */
    0x00, 0x06,                                     /* cipher suites len=6 */
    0xc0, 0x05, 0x00, 0x3d, 0x00, 0x8d,             /* suites */
    0x00,                                           /* compression len=0 quirk (1 byte!) */
    0x00, 0x0a,                                     /* extensions len (len(exts)-2 quirk!) */
    0x00, 0x04, 0x00, 0x02, 0x00, 0x17,             /* truncated_hmac = 0x0017 */
    0x00, 0x0b, 0x00, 0x02, 0x01, 0x00              /* ec_point_formats: uncompressed */
  };
  uint8_t ch[2 + 32 + sizeof(ch_tail)];
  ch[0] = 0x03;
  ch[1] = 0x03;
  memcpy(ch + 2, tls->client_random, 32);
  memcpy(ch + 34, ch_tail, sizeof(ch_tail));

  GByteArray *hs1 = g_byte_array_new();
  wrap_neg_hdr(tls, hs1, 0x01, ch, sizeof(ch));

  GByteArray *pkt1 = g_byte_array_new();
  uint8_t cmd44[4] = { 0x44, 0x00, 0x00, 0x00 };
  g_byte_array_append(pkt1, cmd44, 4);
  append_tls_record(pkt1, 0x16, hs1->data, hs1->len);
  g_byte_array_free(hs1, TRUE);

  uint8_t *rsp1 = NULL;
  size_t rsp1_len = 0;
  gboolean ok = syna_usb_cmd(tls->usb, pkt1->data, pkt1->len, &rsp1, &rsp1_len, cancellable, error);
  g_byte_array_free(pkt1, TRUE);
  if (!ok)
    return FALSE;

  ok = parse_tls_response(tls, rsp1, rsp1_len, NULL, error);
  g_free(rsp1);
  if (!ok) {
    g_prefix_error(error, "ServerHello step: ");
    return FALSE;
  }

  /* Generate ephemeral ECDH P-256 keypair and derive master secret + key block */
  tls->session_key = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "prime256v1");
  if (!tls->session_key) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "ECDH keygen failed");
    return FALSE;
  }

  uint8_t pms[32];
  size_t pms_len = sizeof(pms);
  EVP_PKEY_CTX *dctx = EVP_PKEY_CTX_new(tls->session_key, NULL);
  ok = dctx &&
       EVP_PKEY_derive_init(dctx) == 1 &&
       EVP_PKEY_derive_set_peer(dctx, tls->ecdh_q) == 1 &&
       EVP_PKEY_derive(dctx, pms, &pms_len) == 1 &&
       pms_len == 32;
  EVP_PKEY_CTX_free(dctx);
  if (!ok) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO, "ECDH key agreement failed");
    return FALSE;
  }

  uint8_t rnd_seed[64];
  memcpy(rnd_seed, tls->client_random, 32);
  memcpy(rnd_seed + 32, tls->server_random, 32);

  uint8_t ms_seed[13 + 64];
  memcpy(ms_seed, "master secret", 13);
  memcpy(ms_seed + 13, rnd_seed, 64);
  syna_tls_prf(pms, 32, ms_seed, sizeof(ms_seed), tls->master_secret, 48);
  memset(pms, 0, sizeof(pms));

  uint8_t ke_seed[13 + 64];
  memcpy(ke_seed, "key expansion", 13);
  memcpy(ke_seed + 13, rnd_seed, 64);
  uint8_t key_block[0x120];
  syna_tls_prf(tls->master_secret, 48, ke_seed, sizeof(ke_seed), key_block, sizeof(key_block));
  memcpy(tls->sign_key, key_block + 0x00, 32);
  memcpy(tls->val_key,  key_block + 0x20, 32);
  memcpy(tls->enc_key,  key_block + 0x40, 32);
  memcpy(tls->dec_key,  key_block + 0x60, 32);
  memset(key_block, 0, sizeof(key_block));

  /* Build Certs + ClientKeyExchange + CertificateVerify */
  GByteArray *hs2 = g_byte_array_new();

  /* Certs (preserving sensor quirk headers) */
  GByteArray *cert_body = g_byte_array_new();
  uint16_t clen = (uint16_t)tls->tls_cert_len;
  uint8_t chdr[8] = {
    0x00, (uint8_t)(clen >> 8), (uint8_t)(clen & 0xff),
    0x00, (uint8_t)(clen >> 8), (uint8_t)(clen & 0xff),
    0xac, 0x16
  };
  g_byte_array_append(cert_body, chdr, 8);
  g_byte_array_append(cert_body, tls->tls_cert, (guint)tls->tls_cert_len);
  wrap_neg_hdr(tls, hs2, 0x0b, cert_body->data, cert_body->len);
  g_byte_array_free(cert_body, TRUE);

  /* ClientKeyExchange: 0x04 + x_le[32] + y_le[32] */
  uint8_t pub_oct[65];
  size_t pub_oct_len = 0;
  if (EVP_PKEY_get_octet_string_param(tls->session_key, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY,
                                      pub_oct, sizeof(pub_oct), &pub_oct_len) != 1 ||
      pub_oct_len != 65 || pub_oct[0] != 0x04) {
    g_byte_array_free(hs2, TRUE);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "Failed to export ECDH pubkey");
    return FALSE;
  }
  uint8_t kex[65];
  memcpy(kex, pub_oct, sizeof(kex));
  wrap_neg_hdr(tls, hs2, 0x10, kex, sizeof(kex));

  /* CertificateVerify: ECDSA(Prehashed SHA256) */
  uint8_t hs_digest[32];
  digest_neg_copy(tls, hs_digest);
  uint8_t cv_sig[80];
  size_t cv_sig_len = sizeof(cv_sig);
  EVP_PKEY_CTX *sctx = EVP_PKEY_CTX_new(tls->priv_key, NULL);
  ok = sctx &&
       EVP_PKEY_sign_init(sctx) == 1 &&
       EVP_PKEY_CTX_set_signature_md(sctx, EVP_sha256()) == 1 &&
       EVP_PKEY_sign(sctx, cv_sig, &cv_sig_len, hs_digest, 32) == 1;
  EVP_PKEY_CTX_free(sctx);
  if (!ok) {
    g_byte_array_free(hs2, TRUE);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "ECDSA CertificateVerify failed");
    return FALSE;
  }
  wrap_neg_hdr(tls, hs2, 0x0f, cv_sig, cv_sig_len);

  /* Build Finished (encrypted!) */
  tls->secure_tx = TRUE;
  uint8_t fin_digest[32], verify_data[12];
  digest_neg_copy(tls, fin_digest);
  uint8_t fin_seed[15 + 32];
  memcpy(fin_seed, "client finished", 15);
  memcpy(fin_seed + 15, fin_digest, 32);
  syna_tls_prf(tls->master_secret, 48, fin_seed, sizeof(fin_seed), verify_data, 12);

  uint8_t fin_msg[4 + 12] = { 0x14, 0x00, 0x00, 0x0c };
  memcpy(fin_msg + 4, verify_data, 12);
  uint8_t *fin_rec = NULL;
  size_t fin_rec_len = 0;
  if (!tls_sign_and_encrypt(tls, 0x16, fin_msg, sizeof(fin_msg), &fin_rec, &fin_rec_len, error)) {
    g_byte_array_free(hs2, TRUE);
    return FALSE;
  }

  GByteArray *pkt2 = g_byte_array_new();
  g_byte_array_append(pkt2, cmd44, 4);
  append_tls_record(pkt2, 0x16, hs2->data, hs2->len);
  g_byte_array_free(hs2, TRUE);
  static const uint8_t ccs[6] = { 0x14, 0x03, 0x03, 0x00, 0x01, 0x01 };
  g_byte_array_append(pkt2, ccs, sizeof(ccs));
  g_byte_array_append(pkt2, fin_rec, (guint)fin_rec_len);
  g_free(fin_rec);

  uint8_t *rsp2 = NULL;
  size_t rsp2_len = 0;
  ok = syna_usb_cmd(tls->usb, pkt2->data, pkt2->len, &rsp2, &rsp2_len, cancellable, error);
  g_byte_array_free(pkt2, TRUE);
  if (!ok)
    return FALSE;

  ok = parse_tls_response(tls, rsp2, rsp2_len, NULL, error);
  g_free(rsp2);
  if (!ok)
    g_prefix_error(error, "Finished step: ");
  return ok;
}

gboolean
syna_tls_cmd(SynaTls *tls,
             const uint8_t *cmd, size_t cmd_len,
             uint8_t **rsp, size_t *rsp_len,
             GCancellable *cancellable,
             GError **error)
{
  if (!(tls->secure_rx && tls->secure_tx))
    return syna_usb_cmd(tls->usb, cmd, cmd_len, rsp, rsp_len, cancellable, error);

  uint8_t *rec = NULL;
  size_t rec_len = 0;
  if (!tls_sign_and_encrypt(tls, 0x17, cmd, cmd_len, &rec, &rec_len, error))
    return FALSE;

  uint8_t *raw_rsp = NULL;
  size_t raw_len = 0;
  gboolean ok = syna_usb_cmd(tls->usb, rec, rec_len, &raw_rsp, &raw_len, cancellable, error);
  g_free(rec);
  if (!ok)
    return FALSE;

  GByteArray *app_out = g_byte_array_new();
  ok = parse_tls_response(tls, raw_rsp, raw_len, app_out, error);
  g_free(raw_rsp);
  if (!ok) {
    g_byte_array_free(app_out, TRUE);
    return FALSE;
  }

  if (rsp_len)
    *rsp_len = app_out->len;
  if (rsp)
    *rsp = g_byte_array_free(app_out, FALSE);
  else
    g_byte_array_free(app_out, TRUE);
  return TRUE;
}

gboolean
syna_tls_encrypt_priv_key(SynaTls *tls, const uint8_t x_be[32], const uint8_t y_be[32],
                          const uint8_t d_be[32], uint8_t **out, size_t *out_len,
                          GError **error)
{
  /* m = x_le(32) + y_le(32) + d_le(32) + PKCS7 pad(16) = 112 bytes */
  uint8_t m[112];
  reverse_copy(m + 0,  x_be, 32);
  reverse_copy(m + 32, y_be, 32);
  reverse_copy(m + 64, d_be, 32);
  memset(m + 96, 16, 16);

  uint8_t iv[16];
  if (RAND_bytes(iv, sizeof(iv)) != 1) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "RAND_bytes failed");
    return FALSE;
  }

  uint8_t *res = g_malloc(1 + 16 + 112 + 32);
  res[0] = 0x02;
  memcpy(res + 1, iv, 16);

  EVP_CIPHER_CTX *cctx = EVP_CIPHER_CTX_new();
  int outl1 = 0, outl2 = 0;
  gboolean ok = cctx &&
                EVP_EncryptInit_ex(cctx, EVP_aes_256_cbc(), NULL, tls->psk_enc_key, iv) == 1 &&
                EVP_CIPHER_CTX_set_padding(cctx, 0) == 1 &&
                EVP_EncryptUpdate(cctx, res + 17, &outl1, m, sizeof(m)) == 1 &&
                EVP_EncryptFinal_ex(cctx, res + 17 + outl1, &outl2) == 1;
  EVP_CIPHER_CTX_free(cctx);
  memset(m, 0, sizeof(m));

  if (!ok || !hmac_sha256(tls->psk_val_key, 32, res + 1, 16 + 112, res + 1 + 16 + 112)) {
    g_free(res);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "Failed to encrypt privkey");
    return FALSE;
  }

  *out = res;
  *out_len = 1 + 16 + 112 + 32;
  return TRUE;
}

gboolean
syna_tls_make_hs_cert(const uint8_t x_be[32], const uint8_t y_be[32],
                      uint8_t **out, size_t *out_len, GError **error)
{
  uint8_t key[16];
  uint8_t seed[15 + 16 + 2];
  uint8_t hs_d_le[32], hs_d_be[32];

  memcpy(key, password_hardcoded, 16);
  memcpy(seed, "HS_KEY_PAIR_GEN", 15);
  memcpy(seed + 15, password_hardcoded + 16, 16);
  seed[31] = 0xaa;
  seed[32] = 0xaa;
  syna_tls_prf(key, 16, seed, sizeof(seed), hs_d_le, 32);
  reverse_copy(hs_d_be, hs_d_le, 32);

  EVP_PKEY *hs_pk = pkey_from_priv_be(hs_d_be);
  memset(hs_d_be, 0, sizeof(hs_d_be));
  if (!hs_pk) {
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "HS key derive failed");
    return FALSE;
  }

  uint8_t *buf = g_malloc0(444);
  /* msg header: 0x17, 0x20 (LE u32s) */
  buf[0] = 0x17;
  buf[4] = 0x20;
  reverse_copy(buf + 8, x_be, 32);
  reverse_copy(buf + 8 + 32 + 0x24, y_be, 32);
  size_t msg_len = 8 + 32 + 0x24 + 32 + 0x4c;

  uint8_t sig[96];
  size_t sig_len = sizeof(sig);
  EVP_MD_CTX *mctx = EVP_MD_CTX_new();
  gboolean ok = mctx &&
                EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, hs_pk) == 1 &&
                EVP_DigestSign(mctx, sig, &sig_len, buf, msg_len) == 1;
  EVP_MD_CTX_free(mctx);
  EVP_PKEY_free(hs_pk);

  if (!ok || msg_len + 4 + sig_len > 444) {
    g_free(buf);
    g_set_error(error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL, "HS cert sign failed");
    return FALSE;
  }

  buf[msg_len + 0] = (uint8_t)(sig_len & 0xff);
  buf[msg_len + 1] = (uint8_t)((sig_len >> 8) & 0xff);
  buf[msg_len + 2] = (uint8_t)((sig_len >> 16) & 0xff);
  buf[msg_len + 3] = (uint8_t)((sig_len >> 24) & 0xff);
  memcpy(buf + msg_len + 4, sig, sig_len);

  *out = buf;
  *out_len = 444;
  return TRUE;
}

void
syna_tls_get_crt_hardcoded(const uint8_t **out, size_t *out_len)
{
  *out = crt_hardcoded;
  *out_len = sizeof(crt_hardcoded);
}
