/*
 * PANIC: the steps of amf_initialize() and amf_terminate() that do more than
 * one call, so that a box (src/box) can run the AMF next to other NFs in one
 * process. A box also includes the AMF's own headers for everything else
 * (notes/core/revisao-codigo.md item 12).
 */

#ifndef AMF_PART_H
#define AMF_PART_H

#include "ogs-core.h"

#ifdef __cplusplus
extern "C" {
#endif

int amf_part_config(void);
int amf_part_restore(void);
int amf_part_open(void);
void amf_part_close(void);

#ifdef __cplusplus
}
#endif

#endif /* AMF_PART_H */
