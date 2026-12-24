#ifndef HTTP_API_DEVICE_COMBINE_H
#define HTTP_API_DEVICE_COMBINE_H

/* POST /api/devices/combine (docs/API.md 3.11). 1 when the path was this route (the answer is sent) */
int http_api_device_combine_handle(int client_fd, const char *method, const char *clean_path, const char *body);

#endif
