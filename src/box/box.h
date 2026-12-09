/*
 * PANIC: a box runs several NFs (its "parts") in one process, with one event
 * loop. Each part keeps its own state machine; the box decides whose each event
 * is. The first part of the table also owns what the parts share, which is the
 * NRF management of the process.
 */

#ifndef BOX_H
#define BOX_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int __box_log_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __box_log_domain

typedef struct box_part_s {
    OpenAPI_nf_type_e nf_type;  /* requester type of its SBI transactions */
    const char *uri_prefix;     /* SBI requests with this path prefix are its */
    int event_base;             /* its private events: base < id < top */
    int event_top;
    void *state_initial;        /* its state machine, as for ogs_fsm_init() */
    void *state_final;
} box_part_t;

/* After box_self_client(). Refuses a peer of a part's type that is not the box
 * itself (notes/adr/0009, decision 2) */
int box_start(const box_part_t *parts, int num_of_parts);
void box_stop(void);

/* Warns about the keys under section that only the first part's section sets */
void box_warn_ignored_keys(const char *section);

/* box.sbi_in_process in the YAML: technique T2 instead of T1 (notes/adr/0004) */
bool box_sbi_in_process(void);

/*
 * box.no_udm_registration in the YAML: the AMF+SMF box neither registers with
 * the UDM nor subscribes to its data changes (notes/adr/0010)
 */
bool box_no_udm_registration(void);

/*
 * Gives self a client, after the SBI open: the parts reach each other at the
 * box's own address, so through this client. With box.sbi_in_process, it
 * delivers in-process (technique T2).
 */
void box_self_client(void);

#ifdef __cplusplus
}
#endif

#endif /* BOX_H */
