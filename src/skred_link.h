#ifndef SKRED_LINK_H
#define SKRED_LINK_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "miniz.h"

#define SKRED_WEB_BASE_URL "https://octetta.github.io/skred-web/#code="
#define SKRED_LINK_MAX_DECODED (256 * 1024)

static inline size_t skred_b64url_encode(const uint8_t *in, size_t len,
                                         char *out, size_t out_cap) {
  static const char tbl[65] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3) {
    uint32_t v = ((uint32_t)in[i]) << 16;
    if (i + 1 < len) v |= ((uint32_t)in[i + 1]) << 8;
    if (i + 2 < len) v |= (uint32_t)in[i + 2];
    if (o + 4 >= out_cap) return 0;
    out[o++] = tbl[(v >> 18) & 63];
    out[o++] = tbl[(v >> 12) & 63];
    if (i + 1 < len) out[o++] = tbl[(v >> 6) & 63];
    if (i + 2 < len) out[o++] = tbl[v & 63];
  }
  if (o >= out_cap) return 0;
  out[o] = '\0';
  return o;
}

static inline int skred_b64url_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
  if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
  if (c == '-' || c == '+') return 62;
  if (c == '_' || c == '/') return 63;
  return -1;
}

static inline int skred_b64url_decode(const char *in, size_t in_len,
                                      uint8_t **out_buf, size_t *out_len) {
  if (!in || !out_buf || !out_len) return -1;
  while (in_len > 0 && in[in_len - 1] == '=') in_len--;
  size_t max_bytes = (in_len * 3) / 4 + 4;
  uint8_t *buf = (uint8_t *)malloc(max_bytes);
  if (!buf) return -1;
  size_t o = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < in_len; i++) {
    unsigned char ch = (unsigned char)in[i];
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
    int v = skred_b64url_val(ch);
    if (v < 0) {
      free(buf);
      return -1;
    }
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      buf[o++] = (uint8_t)((acc >> bits) & 0xFF);
    }
  }
  *out_buf = buf;
  *out_len = o;
  return 0;
}

/* Returns 1 if input contains a #code= or ?code= or code= payload and writes
 * pointer + length of the Base64URL token. */
static inline int skred_link_extract_payload(const char *input,
                                             const char **start_out,
                                             size_t *len_out) {
  if (!input || !input[0]) return 0;
  const char *p = strstr(input, "#code=");
  if (p) {
    p += 6;
  } else if ((p = strstr(input, "?code=")) != NULL) {
    p += 6;
  } else if ((p = strstr(input, "&code=")) != NULL) {
    p += 6;
  } else if (strncmp(input, "code=", 5) == 0) {
    p = input + 5;
  } else {
    return 0;
  }
  const char *e = p;
  while (*e && *e != '&' && *e != '#' && *e != ' ' && *e != '\t' &&
         *e != '\r' && *e != '\n') {
    e++;
  }
  if (e == p) return 0;
  if (start_out) *start_out = p;
  if (len_out) *len_out = (size_t)(e - p);
  return 1;
}

/* Compresses Skode text with RFC 1951 raw deflate + Base64URL.
 * If base_url is non-NULL, prepends it (e.g. SKRED_WEB_BASE_URL).
 * Returns 0 on success, -1 on error. */
static inline int skred_link_encode(const char *text, size_t text_len,
                                    const char *base_url,
                                    char *out, size_t out_cap) {
  if (!text || text_len == 0 || !out || out_cap < 16) return -1;
  size_t zlen = 0;
  void *zbuf = tdefl_compress_mem_to_heap(text, text_len, &zlen,
                                          TDEFL_DEFAULT_MAX_PROBES);
  if (!zbuf || zlen == 0) {
    if (zbuf) mz_free(zbuf);
    return -1;
  }
  size_t prefix_len = 0;
  if (base_url && base_url[0]) {
    prefix_len = strlen(base_url);
    if (prefix_len + 8 >= out_cap) {
      mz_free(zbuf);
      return -1;
    }
    memcpy(out, base_url, prefix_len);
  }
  size_t b64len = skred_b64url_encode((const uint8_t *)zbuf, zlen,
                                      out + prefix_len, out_cap - prefix_len);
  mz_free(zbuf);
  if (b64len == 0) return -1;
  return 0;
}

/* Decodes a #code= URL or payload into a heap-allocated NUL-terminated string.
 * Caller frees *out_text with free(). Returns 0 on success, -1 on error. */
static inline int skred_link_decode(const char *input,
                                    char **out_text, size_t *out_len) {
  if (!input || !out_text) return -1;
  const char *payload = NULL;
  size_t payload_len = 0;
  if (!skred_link_extract_payload(input, &payload, &payload_len)) return -1;

  uint8_t *zbuf = NULL;
  size_t zlen = 0;
  if (skred_b64url_decode(payload, payload_len, &zbuf, &zlen) != 0 || !zbuf || zlen == 0) {
    free(zbuf);
    return -1;
  }

  size_t dlen = 0;
  void *dbuf = tinfl_decompress_mem_to_heap(zbuf, zlen, &dlen, 0);
  free(zbuf);
  if (!dbuf || dlen == 0 || dlen > SKRED_LINK_MAX_DECODED) {
    if (dbuf) mz_free(dbuf);
    return -1;
  }

  char *res = (char *)malloc(dlen + 1);
  if (!res) {
    mz_free(dbuf);
    return -1;
  }
  memcpy(res, dbuf, dlen);
  res[dlen] = '\0';
  mz_free(dbuf);

  *out_text = res;
  if (out_len) *out_len = dlen;
  return 0;
}

#endif /* SKRED_LINK_H */
