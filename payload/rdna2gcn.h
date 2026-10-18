/* rdna2gcn: RDNA (gfx1013, wave64) compute shader -> GCN (gfx7). See rdna2gcn.c.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

struct rdna2gcn_info {
  unsigned src_dwords;  /* source consumed, up to and including s_endpgm */
  unsigned out_dwords;  /* gfx7 code written */
  unsigned vgprs, sgprs;
  unsigned rsrc1_vgprs, rsrc1_sgprs; /* COMPUTE_PGM_RSRC1 fields */
  const char *error;
  unsigned error_at; /* source dword offset */
};

/* Returns 0 on success. out may be 0 to only size the result (out_dwords). */
int rdna2gcn(const unsigned *in, unsigned in_dwords, unsigned *out, unsigned out_cap,
             struct rdna2gcn_info *info);
