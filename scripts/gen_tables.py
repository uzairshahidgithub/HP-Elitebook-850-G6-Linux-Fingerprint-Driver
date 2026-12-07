import sys
import os
sys.path.insert(0, '/usr/lib/python3/dist-packages')

from validitysensor import generated_tables, hw_tables
from validitysensor import blobs_90, blobs_97, blobs_9a, blobs_9d

os.makedirs("src", exist_ok=True)

def fmt_bytes(name, data):
    lines = [f"static const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 16):
        chunk = data[i:i+16]
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    lines.append("};")
    return "\n".join(lines)

with open("src/syna_tables.h", "w") as h:
    h.write("""#pragma once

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
""")

with open("src/syna_tables_data.c", "w") as c:
    c.write('#include "syna_tables.h"\n\n')

    # 1. SensorTypeInfo blobs & table
    st_entries = []
    for idx, st in enumerate(generated_tables.SensorTypeInfo.table):
        bname = f"st_calib_blob_{idx}"
        c.write(fmt_bytes(bname, st.calibration_blob) + "\n")
        st_entries.append((st.sensor_type, st.bytes_per_line, st.repeat_multiplier,
                           st.lines_per_calibration_data, st.line_width, bname, len(st.calibration_blob)))
    c.write("static const SynaSensorTypeInfo sensor_type_table[] = {\n")
    for st_t, bpl, rm, lpcd, lw, bname, blen in st_entries:
        c.write(f"  {{ 0x{st_t:04x}, 0x{bpl:04x}, {rm}, {lpcd}, {lw}, {bname}, {blen} }},\n")
    c.write("};\n\n")

    # 2. SensorCaptureProg blobs & table
    cp_entries = []
    for idx, cp in enumerate(generated_tables.SensorCaptureProg.table):
        combined = b"".join(cp.blobs)
        bname = f"cp_blob_{idx}"
        c.write(fmt_bytes(bname, combined) + "\n")
        cp_entries.append((cp.major, cp.minor, cp.build, cp.u1, cp.dev_type, cp.a0, cp.a1, bname, len(combined)))
    c.write("static const SynaSensorCaptureProg capture_prog_table[] = {\n")
    for mj, mn, bld, u1, dt, a0, a1, bname, blen in cp_entries:
        c.write(f"  {{ 0x{mj:04x}, 0x{mn:04x}, 0x{bld:04x}, 0x{u1:04x}, 0x{dt:04x}, 0x{a0:04x}, 0x{a1:04x}, {bname}, {blen} }},\n")
    c.write("};\n\n")

    # 3. DeviceInfo table
    c.write("static const SynaDeviceInfo device_info_table[] = {\n")
    for di in hw_tables.dev_info_table:
        esc = di.name.replace("\\", "\\\\").replace('"', '\\"')
        c.write(f'  {{ 0x{di.major:04x}, 0x{di.type:04x}, 0x{di.version:02x}, 0x{di.version_mask:02x}, "{esc}" }},\n')
    c.write("};\n\n")

    # 4. FlashIcInfo table
    c.write("static const SynaFlashIcInfo flash_ic_table[] = {\n")
    for fi in hw_tables.flash_ic_table:
        c.write(f'  {{ "{fi.name}", {fi.size}U, 0x{fi.jid0:04x}, 0x{fi.jid1:04x}, 0x{fi.secror_size:x}U, 0x{fi.sector_erase_cmd:02x} }},\n')
    c.write("};\n\n")

    # 5. Per-PID blobs (90, 97, 9a, 9d)
    for tag, mod in [("90", blobs_90), ("97", blobs_97), ("9a", blobs_9a), ("9d", blobs_9d)]:
        c.write(fmt_bytes(f"blob_{tag}_init", mod.init_hardcoded) + "\n")
        c.write(fmt_bytes(f"blob_{tag}_clean", mod.init_hardcoded_clean_slate) + "\n")
        c.write(fmt_bytes(f"blob_{tag}_reset", mod.reset_blob) + "\n")
        c.write(fmt_bytes(f"blob_{tag}_dbwe", mod.db_write_enable) + "\n\n")

    c.write("""static const SynaPidBlobs pid_blobs_table[] = {
  { 0x138a, 0x0090, blob_90_init, sizeof(blob_90_init), blob_90_clean, sizeof(blob_90_clean), blob_90_reset, sizeof(blob_90_reset), blob_90_dbwe, sizeof(blob_90_dbwe) },
  { 0x138a, 0x0097, blob_97_init, sizeof(blob_97_init), blob_97_clean, sizeof(blob_97_clean), blob_97_reset, sizeof(blob_97_reset), blob_97_dbwe, sizeof(blob_97_dbwe) },
  { 0x138a, 0x009d, blob_9d_init, sizeof(blob_9d_init), blob_9d_clean, sizeof(blob_9d_clean), blob_9d_reset, sizeof(blob_9d_reset), blob_9d_dbwe, sizeof(blob_9d_dbwe) },
  { 0x138a, 0x00ab, blob_97_init, sizeof(blob_97_init), blob_97_clean, sizeof(blob_97_clean), blob_97_reset, sizeof(blob_97_reset), blob_97_dbwe, sizeof(blob_97_dbwe) },
  { 0x06cb, 0x009a, blob_9a_init, sizeof(blob_9a_init), blob_9a_clean, sizeof(blob_9a_clean), blob_9a_reset, sizeof(blob_9a_reset), blob_9a_dbwe, sizeof(blob_9a_dbwe) },
  { 0x06cb, 0x00b7, blob_9a_init, sizeof(blob_9a_init), blob_9a_clean, sizeof(blob_9a_clean), blob_9a_reset, sizeof(blob_9a_reset), blob_9a_dbwe, sizeof(blob_9a_dbwe) },
};

const SynaSensorTypeInfo *syna_lookup_sensor_type(uint16_t sensor_type) {
  for (size_t i = 0; i < sizeof(sensor_type_table) / sizeof(sensor_type_table[0]); i++) {
    if (sensor_type_table[i].sensor_type == sensor_type)
      return &sensor_type_table[i];
  }
  return NULL;
}

static unsigned int fuzzy_score(uint16_t expected, uint16_t actual) {
  if (expected == actual) return 2;
  if (expected == 0xffff) return 1;
  return 0;
}

const uint8_t *syna_lookup_capture_prog(uint16_t major, uint16_t minor, uint16_t build,
                                        uint16_t u1, uint16_t dev_type, uint16_t a0,
                                        uint16_t a1, size_t *out_len) {
  unsigned int max_score = 0;
  const SynaSensorCaptureProg *best = NULL;

  for (size_t i = 0; i < sizeof(capture_prog_table) / sizeof(capture_prog_table[0]); i++) {
    const SynaSensorCaptureProg *p = &capture_prog_table[i];
    if (p->major != 0xffff && p->major != major) continue;
    if (p->dev_type != 0xffff && p->dev_type != dev_type) continue;
    if (p->a0 != 0xffff && p->a0 != a0) continue;
    if (p->a1 != 0xffff && p->a1 != a1) continue;

    unsigned int m = 0;
    m |= fuzzy_score(p->major, major); m <<= 2;
    m |= fuzzy_score(p->minor, minor); m <<= 2;
    m |= fuzzy_score(p->build, build); m <<= 2;
    m |= fuzzy_score(p->u1, u1);
    if (m > max_score) {
      max_score = m;
      best = p;
    }
  }
  if (!best) return NULL;
  if (out_len) *out_len = best->blob_len;
  return best->blob;
}

const SynaDeviceInfo *syna_lookup_device_info(uint16_t major, uint16_t ver) {
  const SynaDeviceInfo *fuzzy_match = NULL;
  for (size_t i = 0; i < sizeof(device_info_table) / sizeof(device_info_table[0]); i++) {
    const SynaDeviceInfo *d = &device_info_table[i];
    if (d->major != major) continue;
    uint8_t masked_ver = d->version & d->version_mask;
    if (ver == 0 || masked_ver == 0) {
      fuzzy_match = d;
    } else if (ver == masked_ver) {
      return d;
    }
  }
  return fuzzy_match;
}

const SynaFlashIcInfo *syna_lookup_flash_ic(uint16_t jid0, uint16_t jid1, uint32_t size) {
  for (size_t i = 0; i < sizeof(flash_ic_table) / sizeof(flash_ic_table[0]); i++) {
    if (flash_ic_table[i].jid0 == jid0 && flash_ic_table[i].jid1 == jid1 && flash_ic_table[i].size == size)
      return &flash_ic_table[i];
  }
  return NULL;
}

const SynaPidBlobs *syna_lookup_pid_blobs(uint16_t vid, uint16_t pid) {
  for (size_t i = 0; i < sizeof(pid_blobs_table) / sizeof(pid_blobs_table[0]); i++) {
    if (pid_blobs_table[i].vid == vid && pid_blobs_table[i].pid == pid)
      return &pid_blobs_table[i];
  }
  return NULL;
}
""")

print("Generated src/syna_tables.h and src/syna_tables_data.c successfully.")
