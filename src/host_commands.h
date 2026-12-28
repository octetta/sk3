#ifndef SKRED_HOST_COMMANDS_H
#define SKRED_HOST_COMMANDS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*print)(void *userdata, const char *fmt, ...);
    void (*restart)(void *userdata, int voices, int bufsize);
    void (*stop)(void *userdata);
    void (*start)(void *userdata);
    void (*clear)(void *userdata);
    void (*quit)(void *userdata);
    void *userdata;
} skred_host_env_t;

void skred_host_staging_init(void);
void skred_host_staging_cleanup(void);
int skred_host_execute(const char *cmd_line, const skred_host_env_t *env);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_HOST_COMMANDS_H */
