#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../include/abi.h"
#include "../include/kv.h"

#define KV_TABLE_MAX 32

struct kv_entry {
    int used;
    char key[KV_KEY_MAX];
    char value[KV_VALUE_MAX];
};

static struct kv_entry table[KV_TABLE_MAX];
static int fd = -1;
static char server_name[SIMPLE_IPC_NAME_MAX] = {0};

static void cleanup_server(void) {
    /* Release resources and unbind endpoint identity before terminating */
    if (fd >= 0) {
        if (server_name[0] != '\0') {
            ioctl(fd, SIMPLE_IPC_IOC_UNBIND_SERVER, server_name); /* cite: 52, 57 */
        }
        close(fd);
        fd = -1;
    }
}

static void handle_signal(int signo) {
    (void)signo;
    /* Exit cleanly to allow atexit() to trigger cleanup_server() */
    exit(0); /* cite: 58, 60 */
}

int main(int argc, char **argv) {
    struct sigaction sa;

    if (argc != 2) {
        fprintf(stderr, "Usage: %s <endpoint>\n", argv[0]); /* cite: 54, 55 */
        return 1;
    }

    /* Save the endpoint identifier string */
    strncpy(server_name, argv[1], SIMPLE_IPC_NAME_MAX); /* cite: 54 */

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);

    sigaction(SIGINT, &sa, NULL); /* cite: 58, 60 */
    sigaction(SIGTERM, &sa, NULL); /* cite: 58, 60 */

    atexit(cleanup_server); /* cite: 60 */

    /* Open the character device node using the grading-mandated name */
    fd = open("/dev/sisip", O_RDWR); /* cite: 82 */
    if (fd < 0) {
        perror("Failed to open device /dev/sisip");
        return 1;
    }

    /* Bind this server process to the kernel driver endpoint */
    if (ioctl(fd, SIMPLE_IPC_IOC_BIND_SERVER, server_name) < 0) { /* cite: 29, 56 */
        perror("Failed to bind server");
        return 1;
    }

    /* Primary server execution request processing loop */
    while (1) {
        struct ipc msg;
        memset(&msg, 0, sizeof(struct ipc));
        strncpy(msg.endpoint, server_name, SIMPLE_IPC_NAME_MAX);

        /* Block here until the driver relays an incoming client request payload */
        if (ioctl(fd, SIMPLE_IPC_IOC_RECV_REQUEST, &msg) < 0) { /* cite: 34, 35 */
            if (errno == EINTR) continue; /* Handle potential signal interruptions safely */
            break; 
        }

        /* Overlay your structured kv_payload type directly over the transparent packet buffer */
        struct kv_payload *kv_pay = (struct kv_payload *)msg.payload;

        if (kv_pay->op == KV_OP_PUT) {
            /* Required grading log output format */
            printf("PUT K: %s V: %s\n", kv_pay->key, kv_pay->value); /* cite: 63, 64 */
            fflush(stdout);

            int found = 0;
            /* Attempt to find and overwrite an existing matching key entry */
            for (int i = 0; i < KV_TABLE_MAX; i++) {
                if (table[i].used && strcmp(table[i].key, kv_pay->key) == 0) {
                    strncpy(table[i].value, kv_pay->value, KV_VALUE_MAX); /* cite: 108 */
                    found = 1;
                    break;
                }
            }

            /* If it does not exist, find the first empty slot available to populate */
            if (!found) {
                for (int i = 0; i < KV_TABLE_MAX; i++) {
                    if (!table[i].used) {
                        strncpy(table[i].key, kv_pay->key, KV_KEY_MAX);
                        strncpy(table[i].value, kv_pay->value, KV_VALUE_MAX);
                        table[i].used = 1;
                        found = 1;
                        break;
                    }
                }
            }

            kv_pay->status = found ? 0 : -1;

        } else if (kv_pay->op == KV_OP_GET) {
            int found = 0;
            
            for (int i = 0; i < KV_TABLE_MAX; i++) {
                if (table[i].used && strcmp(table[i].key, kv_pay->key) == 0) {
                    strncpy(kv_pay->value, table[i].value, KV_VALUE_MAX);
                    found = 1;
                    break;
                }
            }

            if (found) {
                kv_pay->status = 0;
            } else {
                strncpy(kv_pay->value, "NOT_FOUND", KV_VALUE_MAX);
                kv_pay->status = -1;
            }

            /* Required grading log output format */
            printf("GET K: %s V: %s\n", kv_pay->key, kv_pay->value); /* cite: 63, 65 */
            fflush(stdout);
        }

        /* Forward structural updates back to driver layer to unlock the waiting client */
        if (ioctl(fd, SIMPLE_IPC_IOC_SEND_REPLY, &msg) < 0) { /* cite: 35 */
            break;
        }
    }

    return 0;
}