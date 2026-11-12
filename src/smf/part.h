/*
 * PANIC: the steps of smf_initialize() and smf_terminate() that do more than
 * one call, and the two things only a box does (the local SMF instance and
 * its subscription), so that a box (src/box) can run the SMF next to other
 * NFs in one process. A box also includes the SMF's own headers for
 * everything else (notes/core/revisao-codigo.md item 12).
 */

#ifndef SMF_PART_H
#define SMF_PART_H

#include "ogs-core.h"

#ifdef __cplusplus
extern "C" {
#endif

int smf_part_context_init(void);
void smf_part_instance_add(void);
int smf_part_config(void);
int smf_part_open(void);
void smf_part_subscribe(void);
void smf_part_close(void);
void smf_part_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_PART_H */
