#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/mutex.h>

#include "../include/abi.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Student");
MODULE_DESCRIPTION("Synchronous Opaque Simple-IPC Driver Core");
MODULE_VERSION("1.0");

/* The device name must be sisip for grading consistency */
#define DRIVER_NAME "sisip" /* cite: 82 */

static DECLARE_WAIT_QUEUE_HEAD(server_waitq); /* cite: 47 */
static DECLARE_WAIT_QUEUE_HEAD(client_waitq); /* cite: 47 */

/* Tracking server state and binding ownership */
static char registered_server[SIMPLE_IPC_NAME_MAX] = {0};
static int is_server_bound = 0;
static pid_t server_pid = 0;

/* Global state for the active transit transaction */
static struct ipc active_msg;
static int has_request = 0;   /* Flag: Client request is ready for server fetch */
static int has_reply = 0;     /* Flag: Server reply is ready for client collection */

/* Mutex lock to serialize access to the active message transit data block */
static DEFINE_MUTEX(ipc_bridge_lock);

static long simple_ipc_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
    switch (cmd) {

    case SIMPLE_IPC_IOC_BIND_SERVER: {
        char target_name[SIMPLE_IPC_NAME_MAX];
        if (copy_from_user(target_name, (char __user *)arg, SIMPLE_IPC_NAME_MAX)) { /* cite: 48 */
            return -EFAULT;
        }

        mutex_lock(&ipc_bridge_lock);
        if (is_server_bound) {
            mutex_unlock(&ipc_bridge_lock);
            return -EBUSY; /* Server endpoint is already registered */
        }

        strncpy(registered_server, target_name, SIMPLE_IPC_NAME_MAX);
        is_server_bound = 1;
        server_pid = current->pid; /* Bind instance lock to owner's process identifier */
        mutex_unlock(&ipc_bridge_lock);

        /* Required kernel log format output */
        printk(KERN_INFO "BIND %s\n", registered_server); /* cite: 50, 51 */
        return 0;
    }

    case SIMPLE_IPC_IOC_UNBIND_SERVER: {
        char target_name[SIMPLE_IPC_NAME_MAX];
        if (copy_from_user(target_name, (char __user *)arg, SIMPLE_IPC_NAME_MAX)) { /* cite: 48 */
            return -EFAULT;
        }

        mutex_lock(&ipc_bridge_lock);
        if (is_server_bound && strcmp(registered_server, target_name) == 0 && server_pid == current->pid) {
            /* Required kernel log format output */
            printk(KERN_INFO "UNBIND %s\n", registered_server); /* cite: 50, 52 */
            is_server_bound = 0;
            registered_server[0] = '\0';
            server_pid = 0;

            /* Flush pipelines and safely wake up any blocked clients */
            has_request = 0;
            has_reply = 1; 
            wake_up_interruptible(&client_waitq); /* cite: 47 */
        }
        mutex_unlock(&ipc_bridge_lock);
        return 0;
    }

    case SIMPLE_IPC_IOC_SEND_REQUEST: {
        struct ipc user_req;
        if (copy_from_user(&user_req, (struct ipc __user *)arg, sizeof(struct ipc))) { /* cite: 48 */
            return -EFAULT;
        }

        mutex_lock(&ipc_bridge_lock);
        /* Return error code right away if the targeted endpoint is missing */
        if (!is_server_bound || strcmp(registered_server, user_req.endpoint) != 0) {
            mutex_unlock(&ipc_bridge_lock);
            return -ENXIO;
        }

        /* Populate transit data slots with client request layout fields */
        active_msg = user_req;
        has_request = 1;
        has_reply = 0;
        mutex_unlock(&ipc_bridge_lock);

        /* Wake up the server process waiting in RECV_REQUEST */
        wake_up_interruptible(&server_waitq); /* cite: 47 */

        /* Block the calling client context synchronously until a reply flag turns true */
        if (wait_event_interruptible(client_waitq, has_reply == 1)) { /* cite: 45, 46, 47 */
            return -ERESTARTSYS;
        }

        return 0;
    }

    case SIMPLE_IPC_IOC_RECV_REQUEST:
        /* Block the server until a client pushes a transaction request entry */
        if (wait_event_interruptible(server_waitq, has_request == 1)) { /* cite: 47 */
            return -ERESTARTSYS;
        }

        mutex_lock(&ipc_bridge_lock);
        if (copy_to_user((struct ipc __user *)arg, &active_msg, sizeof(struct ipc))) { /* cite: 48 */
            mutex_unlock(&ipc_bridge_lock);
            return -EFAULT;
        }
        has_request = 0; /* Clear consumed flag */
        mutex_unlock(&ipc_bridge_lock);
        return 0;

    case SIMPLE_IPC_IOC_SEND_REPLY: {
        struct ipc user_reply;
        if (copy_from_user(&user_reply, (struct ipc __user *)arg, sizeof(struct ipc))) { /* cite: 48 */
            return -EFAULT;
        }

        mutex_lock(&ipc_bridge_lock);
        /* Overlay reply values over global memory layout state tracker */
        memcpy(active_msg.payload, user_reply.payload, SIMPLE_IPC_PAYLOAD_MAX);
        active_msg.payload_len = user_reply.payload_len;
        has_reply = 1;
        mutex_unlock(&ipc_bridge_lock);

        /* Wake up the blocked client process context thread */
        wake_up_interruptible(&client_waitq); /* cite: 47 */
        return 0;
    }

    case SIMPLE_IPC_IOC_RECV_REPLY:
        mutex_lock(&ipc_bridge_lock);
        /* Pass the final updated transit context block back down to user space */
        if (copy_to_user((struct ipc __user *)arg, &active_msg, sizeof(struct ipc))) { /* cite: 48 */
            mutex_unlock(&ipc_bridge_lock);
            return -EFAULT;
        }
        has_reply = 0; /* Completed transaction cycle */
        mutex_unlock(&ipc_bridge_lock);
        return 0;

    default:
        return -ENOTTY;
    }
}

/* Guard: Safely unbind server if it terminates abruptly without calling UNBIND */
static int simple_ipc_release(struct inode *inode, struct file *file) {
    mutex_lock(&ipc_bridge_lock);
    if (is_server_bound && server_pid == current->pid) {
        printk(KERN_INFO "UNBIND %s\n", registered_server); /* cite: 50, 52 */
        is_server_bound = 0;
        registered_server[0] = '\0';
        server_pid = 0;
        
        /* Unblock any client threads waiting for a response */
        has_reply = 1;
        wake_up_interruptible(&client_waitq); /* cite: 47 */
    }
    mutex_unlock(&ipc_bridge_lock);
    return 0;
}

static const struct file_operations simple_ipc_fops = {
    .owner = THIS_MODULE,
    .unlocked_ioctl = simple_ipc_ioctl,
    .release = simple_ipc_release, /* Track file desc cleanups */
#ifdef CONFIG_COMPAT
    .compat_ioctl = simple_ipc_ioctl,
#endif
};

static struct miscdevice simple_ipc_dev = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = DRIVER_NAME,
    .fops = &simple_ipc_fops,
    .mode = 0666, /* Automated setup with reading/writing user privileges */
};

static int __init simple_ipc_init(void) {
    int ret;

    ret = misc_register(&simple_ipc_dev);
    if (ret)
        return ret;

    pr_info("simple_ipc: module loaded\n");
    return 0;
}

static void __exit simple_ipc_exit(void) {
    misc_deregister(&simple_ipc_dev);
    pr_info("simple_ipc: module unloaded\n");
}

module_init(simple_ipc_init);
module_exit(simple_ipc_exit);