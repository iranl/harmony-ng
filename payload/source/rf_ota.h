#ifndef HARMONY_RF_OTA_H
#define HARMONY_RF_OTA_H

#include "rf_state.h"
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

void ota_set_progress(uint32_t sent_bytes, uint16_t sent_chunks);
void ota_set_status(int status, bool in_prog, const char *err);
void ota_note_chunk_ack(uint8_t slot, const uint8_t *payload); /* every RF_MSG_ACK; uses windowed OTA chunk ACKs of the remote being updated only */
void *rf_ota_sender_worker(void *arg);
/* Sends RF_OTA_SYSTEM_IMAGE (kernel and root file system) to the remote of slot arg; progress and
 * result as the remote_ui update's (g_rf_ota). The remote checks it, installs it and restarts. */
void *rf_system_ota_worker(void *arg);
/* The windowed transfer of RF_OTA_HDR_DATA frames (OTA and remote plugin blobs): true when the
 * remote has every chunk from start to tot_chunks, else err says why */
bool rf_send_windowed(FILE *f, uint8_t target_slot, uint32_t start, uint32_t tot_chunks, uint32_t tot_bytes,
                      void (*progress)(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes),
                      const char *label, char *err, size_t err_sz);
bool rf_ota_verify_manifest(const uint8_t *digest, char *err_buf, size_t err_sz);
/* The same for the image named name in the manifest's bin/arm/ (RF_OTA_STATIC_IMAGE or
 * RF_OTA_SHARED_IMAGE) */
bool rf_ota_verify_manifest_for(const char *name, const uint8_t *digest, char *err_buf, size_t err_sz);
/* The two remote images of a release (scripts/publish_ota.py, bin/arm/): the static one runs on
 * every remote of the platform; the shared-library one, smaller, needs the C library of the
 * Linux 6.18 root file system and goes to remotes whose root file system reports that library
 * (rf_remote_takes_shared_image) */
#define RF_OTA_STATIC_IMAGE "remote_ui.ota.gz"
#define RF_OTA_SHARED_IMAGE "remote_ui-shared.ota.gz"
/* The Linux 6.18 system of a screen remote (build/build_remote_system.sh) */
#define RF_OTA_SYSTEM_IMAGE "remote_system.tar"
#define RF_OTA_SYSTEM_IMAGE_RECORD "/tmp/remote_system.channel"
/* The channel a retained remote image (/tmp/remote_ui.ota.gz) was checked for, next to it */
#define RF_OTA_IMAGE_RECORD "/tmp/remote_ui.ota.channel"
#define RF_OTA_SHARED_IMAGE_RECORD "/tmp/remote_ui-shared.ota.channel"
/* Downloads the remote image name (RF_OTA_*_IMAGE) of the update source to path, with its signed
 * manifest in /tmp: 0 when it is there, 3 when the release lists no such image, else another
 * value. update.sh fetch-remote-ota, else hub_fetch; tests replace it. */
extern int (*g_rf_ota_fetch)(const char *name, const char *path);
/* One download of it without update.sh: url to path with hub_fetch, 0 when it ended well; tests
 * replace it */
extern int (*g_rf_ota_hub_fetch)(const char *url, const char *path, int timeout_s);
/* The manifest file names bin/arm/<name>. Only whether to ask for it: the check of the signature
 * and the digest is rf_ota_verify_manifest_for */
bool rf_ota_manifest_lists(const char *manifest, const char *name);
void rf_ota_record_image_channel(const char *record_path, const uint8_t digest[32]);
bool rf_ota_retained_image_usable(const char *image_path, const char *record_path, char *why, size_t why_sz);
/* The update source for a remote image download: source= of update_state.conf when it fits
 * out_sz and has only URL characters the update API accepts, else the project's default */
void get_ota_repo_source(char *out_repo, size_t out_sz);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_RF_OTA_H */
