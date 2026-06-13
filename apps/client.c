#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../include/abi.h"
#include "../include/kv.h"

static void usage(const char *prog) {
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  %s <endpoint> PUT <key> <value>\n", prog); /* cite: 71 */
    fprintf(stderr, "  %s <endpoint> GET <key>\n", prog); /* cite: 73 */
}

static int parse_op(const char *op) {
    if (strcmp(op, "PUT") == 0)
        return KV_OP_PUT;

    if (strcmp(op, "GET") == 0)
        return KV_OP_GET;

    return -EINVAL;
}

int main(int argc, char **argv) {
    int fd;
    int op;
    struct ipc msg;
    struct kv_payload kv_pay;

    if (argc < 4) {
        usage(argv[0]);
        return 1;
    }

    /* Parse the operation type using your built-in function */
    op = parse_op(argv[2]); /* cite: 67 */
    if (op < 0) {
        fprintf(stderr, "Error: Unknown operation '%s'\n", argv[2]);
        usage(argv[0]);
        return 1;
    }

    /* Ensure PUT has a value argument provided */
    if (op == KV_OP_PUT && argc != 5) {
        fprintf(stderr, "Error: PUT requires a value parameter.\n");
        usage(argv[0]);
        return 1;
    }

    /* Prepare the structural message payload layout */
    memset(&kv_pay, 0, sizeof(struct kv_payload));
    kv_pay.op = op;

    /* Populate keys and values up to limits safely */
    strncpy(kv_pay.key, argv[3], KV_KEY_MAX - 1);
    if (op == KV_OP_PUT) {
        strncpy(kv_pay.value, argv[4], KV_VALUE_MAX - 1);
    }

    /* Set up the outer opaque transport structure container */
    memset(&msg, 0, sizeof(struct ipc));
    strncpy(msg.endpoint, argv[1], SIMPLE_IPC_NAME_MAX - 1); /* cite: 67 */
    msg.msg_id = 1; /* Basic transaction id */
    
    /* Embed the structured application payload data inside the generic block */
    memcpy(msg.payload, &kv_pay, sizeof(struct kv_payload));
    msg.payload_len = sizeof(struct kv_payload);

    /* Open the character device using the specific grade name constraint */
    fd = open("/dev/sisip", O_RDWR); /* cite: 82 */
    if (fd < 0) {
        perror("Failed to open device /dev/sisip");
        return 1;
    }

    /* Step 1: Send the structured request payload and block synchronously */
    if (ioctl(fd, SIMPLE_IPC_IOC_SEND_REQUEST, &msg) < 0) { /* cite: 33, 68 */
        perror("Failed to send request via ioctl");
        close(fd);
        return 1;
    }

    /* Step 2: Fetch the corresponding synchronous reply block updated by the server */
    if (ioctl(fd, SIMPLE_IPC_IOC_RECV_REPLY, &msg) < 0) {
        perror("Failed to receive reply via ioctl");
        close(fd);
        return 1;
    }

    /* Cast the returned data block back to our structured data layout type */
    struct kv_payload *res_pay = (struct kv_payload *)msg.payload;

    /* For GET requests, print out the final outcome string raw */
    if (op == KV_OP_GET) {
        if (res_pay->status == 0) {
            printf("%s\n", res_pay->value); /* cite: 24, 80 */
        } else {
            printf("NOT_FOUND\n");
        }
    }

    close(fd);
    return 0;
}