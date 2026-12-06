#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// A context is owned by one worker. Only sd_cancel may run concurrently.
// Returned UTF-8 strings live until the next operation or sd_free.
typedef void (*sd_progress)(int row, const char *path, const char *status, uint64_t done,
                            uint64_t total);
void *sd_new(const char *local, const char *remote, const char *host, const char *user,
             const char *port, const char *masks);
void sd_free(void *ctx);
void sd_cancel(void *ctx);
int sd_probe(void *ctx);
int sd_list_folders(void *ctx);
const char *sd_folder(void *ctx, int row);
int sd_compare_directions(void *ctx, int directions);
int sd_compare(void *ctx);
int sd_set_selected(void *ctx, int row, int selected);
int sd_execute(void *ctx, sd_progress progress);
int sd_count(void *ctx);
const char *sd_path(void *ctx, int row);
const char *sd_action(void *ctx, int row);
const char *sd_result(void *ctx, int row);
const char *sd_message(void *ctx);
#ifdef __cplusplus
}
#endif
