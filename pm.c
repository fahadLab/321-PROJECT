#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#define MAX_PROCESSES 64

#define RUNNING 0
#define WAITING 1
#define ZOMBIE  2

typedef struct {
    int pid;
    int ppid;
    int state;
    int exit_status;
} PCB;

PCB table[MAX_PROCESSES];
int count    = 0;
int next_pid = 1;

pthread_mutex_t lock;
pthread_cond_t  cond;

/*  Helpers */
int find_index(int pid) {
    for (int i = 0; i < count; i++)
        if (table[i].pid == pid) return i;
    return -1;
}

void remove_process(int idx) {
    for (int i = idx; i < count - 1; i++)
        table[i] = table[i + 1];
    count--;
}

char *state_str(int s) {
    if (s == RUNNING) return "RUNNING";
    if (s == WAITING) return "WAITING";
    if (s == ZOMBIE)  return "ZOMBIE";
    return "?";
}

/*  pm_ps  – caller have to hold lock */
void pm_ps(FILE *fp) {
    fprintf(fp, "PID PPID STATE EXIT_STATUS\n");
    fprintf(fp, "----------------------------------------------\n");

    for (int i = 0; i < count; i++) {
        PCB p = table[i];
        fprintf(fp, "%d %d %s ", p.pid, p.ppid, state_str(p.state));
        if (p.state == ZOMBIE)
            fprintf(fp, "%d\n", p.exit_status);
        else
            fprintf(fp, "-\n");
    }

    fprintf(fp, "\n");
}

/*  Now Process operations  */

void pm_fork(int parent_pid) {
    pthread_mutex_lock(&lock);

    if (count < MAX_PROCESSES) {
        PCB p;
        p.pid        = ++next_pid;
        p.ppid       = parent_pid;
        p.state      = RUNNING;
        p.exit_status = -1;
        table[count++] = p;
    }

    pthread_cond_broadcast(&cond);
    pthread_mutex_unlock(&lock);
}

void pm_exit(int pid, int status) {
    pthread_mutex_lock(&lock);

    if (pid == 1) { pthread_mutex_unlock(&lock); return; }

    int idx = find_index(pid);
    if (idx == -1) { pthread_mutex_unlock(&lock); return; }

    table[idx].state       = ZOMBIE;
    table[idx].exit_status = status;
    for (int i = 0; i < count; i++)
        if (table[i].ppid == pid)
            table[i].ppid = 1;

    pthread_cond_broadcast(&cond);
    pthread_mutex_unlock(&lock);
}

void pm_kill(int pid) {
    pthread_mutex_lock(&lock);

    if (pid == 1) { pthread_mutex_unlock(&lock); return; }

    int idx = find_index(pid);
    if (idx == -1) { pthread_mutex_unlock(&lock); return; }

    table[idx].state       = ZOMBIE;
    table[idx].exit_status = -9;

    for (int i = 0; i < count; i++)
        if (table[i].ppid == pid)
            table[i].ppid = 1;

    pthread_cond_broadcast(&cond);
    pthread_mutex_unlock(&lock);
}

void pm_wait(int parent_pid, int child_pid) {
    pthread_mutex_lock(&lock);

    int parent_idx = find_index(parent_pid);
    if (parent_idx == -1) { pthread_mutex_unlock(&lock); return; }

    while (1) {
        parent_idx = find_index(parent_pid);
        if (parent_idx == -1) { pthread_mutex_unlock(&lock); return; }
        int found = -1;
        for (int i = 0; i < count; i++) {
            if (table[i].ppid == parent_pid &&
                (child_pid == -1 || table[i].pid == child_pid) &&
                table[i].state == ZOMBIE) {
                found = i;
                break;
            }
        }

        if (found != -1) {
            remove_process(found);
            parent_idx = find_index(parent_pid);
            if (parent_idx != -1)
                table[parent_idx].state = RUNNING;

            pthread_cond_broadcast(&cond);
            pthread_mutex_unlock(&lock);
            return;
        }
        int exists = 0;
        for (int i = 0; i < count; i++) {
            if (table[i].ppid == parent_pid &&
                (child_pid == -1 || table[i].pid == child_pid)) {
                exists = 1;
                break;
            }
        }

        if (!exists) {
            pthread_mutex_unlock(&lock);
            return;
        }
        table[parent_idx].state = WAITING;
        pthread_cond_wait(&cond, &lock);
    }
}

/*  Monitor thread   */
void *monitor_thread(void *arg) {
    FILE *fp = fopen("snapshots.txt", "w");

    pthread_mutex_lock(&lock);
    fprintf(fp, "Initial Process Table\n");
    pm_ps(fp);
    fflush(fp);

    while (1) {
        pthread_cond_wait(&cond, &lock);
        pm_ps(fp);
        fflush(fp);
    }

    pthread_mutex_unlock(&lock);
    fclose(fp);
    return NULL;
}

/*  Worker thread */


void *worker(void *arg) {
    char *filename = (char *)arg;
    FILE *fp = fopen(filename, "r");
    if (!fp) { fprintf(stderr, "Cannot open: %s\n", filename); return NULL; }

    char cmd[32];
    while (fscanf(fp, "%31s", cmd) == 1) {

        if (strcmp(cmd, "fork") == 0) {
            int p;
            if (fscanf(fp, "%d", &p) == 1) pm_fork(p);

        } else if (strcmp(cmd, "exit") == 0) {
            int pid, st;
            if (fscanf(fp, "%d %d", &pid, &st) == 2) pm_exit(pid, st);

        } else if (strcmp(cmd, "wait") == 0) {
            int p, c;
            if (fscanf(fp, "%d %d", &p, &c) == 2) pm_wait(p, c);

        } else if (strcmp(cmd, "kill") == 0) {
            int pid;
            if (fscanf(fp, "%d", &pid) == 1) pm_kill(pid);

        } else if (strcmp(cmd, "sleep") == 0) {
            int ms;
            if (fscanf(fp, "%d", &ms) == 1) usleep((useconds_t)ms * 1000);

        } else if (strcmp(cmd, "ps") == 0) {
            pthread_mutex_lock(&lock);
            pm_ps(stdout);
            pthread_mutex_unlock(&lock);
        }
    }

    fclose(fp);
    return NULL;
}

/*  main */

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s thread0.txt thread1.txt ...\n", argv[0]);
        return 1;
    }

    pthread_mutex_init(&lock, NULL);
    pthread_cond_init(&cond, NULL);
    table[0].pid        = 1;
    table[0].ppid       = 0;
    table[0].state      = RUNNING;
    table[0].exit_status = -1;
    count    = 1;
    next_pid = 1;

    pthread_t monitor;
    pthread_create(&monitor, NULL, monitor_thread, NULL);

    int n = argc - 1;
    pthread_t threads[n];

    for (int i = 0; i < n; i++)
        pthread_create(&threads[i], NULL, worker, argv[i + 1]);

    for (int i = 0; i < n; i++)
        pthread_join(threads[i], NULL);
    usleep(100000);
    return 0;
}
