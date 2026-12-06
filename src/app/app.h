/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * IPP printer application glue (PAPPL).  The encoder, transport and status
 * code live in the parent directory.and do not depend on PAPPL or CUPS.
 */
#ifndef UFR_APP_H
#define UFR_APP_H

#include "../halftone.h"
#include "../job.h"
#include "../status.h"
#include "config.h"

#include <pappl/pappl.h>

#define UFR_DRIVER_NAME "lbp7110cw"
#define UFR_DEVICE_ID "MFG:Canon;MDL:LBP7110Cw;CMD:UFR2LT;"
#define UFR_APP_VERSION "0.1.0"

extern ufr_cfg_t g_cfg;

/* driver.c */
void ufr_register_device_scheme(void);
const char *ufr_autoadd_cb(const char *device_info, const char *device_uri,
                             const char *device_id, void *data);
bool ufr_driver_cb(pappl_system_t *system, const char *driver_name, const char *device_uri,
                     const char *device_id, pappl_pr_driver_data_t *data, ipp_t **attrs,
                     void *cbdata);

/* Per-job interface shared with the PDF filter. */
bool ufr_job_start(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device);
bool ufr_job_page_begin(pappl_job_t *job, int w, int h, ufr_pixfmt_t fmt);
bool ufr_job_page_row(pappl_job_t *job, const uint8_t *line);
bool ufr_job_page_end(pappl_job_t *job);
bool ufr_job_finish(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device);
bool ufr_job_abort(pappl_job_t *job);          /* drop the job without sending */
const ufr_paper_t *ufr_job_paper(pappl_job_t *job);
int ufr_job_mono(pappl_job_t *job);

/* pdf.c */
void ufr_register_filters(pappl_system_t *system);

#endif
