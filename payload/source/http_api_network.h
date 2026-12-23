#ifndef HTTP_API_NETWORK_H
#define HTTP_API_NETWORK_H

#ifdef __cplusplus
extern "C" {
#endif

int http_api_network_handle(int client_fd, const char *method, const char *clean_path,
                            const char *query, const char *body, const char *req);

/* Called for each connection the daemon accepts: while a fixed address is on trial
 * (network_manager.sh), one from another machine to that address is what keeps it. */
void eth_trial_contact(int client_fd);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_NETWORK_H */
