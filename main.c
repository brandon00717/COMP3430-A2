//-----------------------------------------
// NAME: Brandon Narine
// STUDENT NUMBER: 7894367
// COURSE: COMP 3430, SECTION: A01
// INSTRUCTOR: Saulo dos Santos
// ASSIGNMENT: assignment 2, QUESTION: question 1
//
// REMARKS: Multi-level feedback queue CPU scheduler
//
//-----------------------------------------

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NANOS_PER_USEC 1000
#define USEC_PER_SEC   1000000

#define MAX_NAME_LEN 256
#define NUM_PRIORITY_LEVELS 4
#define QUANTUM 50
#define TIME_ALLOTMENT 200
#define MAX_CPUS 64

// Task struct
typedef struct {
    char name[MAX_NAME_LEN];
    int type;
    int remaining_time;
    int odds_of_io;
    int priority;
    int time_at_level;

    // Tracking times for reporting
    int total_time;
    struct timespec arrival_time;
    struct timespec first_run_time;
    struct timespec completion_time;
    int has_run;

    // Delay marker
    int is_delay;
    int delay_time;
} Task;

// Linked list node for queues
typedef struct  TaskNode {
    Task *task;
    struct TaskNode *next;
} TaskNode;

// A FIFO Queue to hold tasks for a specific priority level
typedef struct {
    TaskNode *head;
    TaskNode *tail;
} TaskQueue;

// MLFQ Structure containing 4 queues and synchronization stuff
typedef struct {
    TaskQueue queues[NUM_PRIORITY_LEVELS];
    pthread_mutex_t lock;
    pthread_cond_t task_available;
} MLFQ;

pthread_t cpuThreads[MAX_CPUS];
volatile int cpuKeepAliveFlags[MAX_CPUS];

// Struct to pass ID to thread
typedef struct {
    int id;
} cpuArgs;

// Shared OS State
MLFQ scheduler;
TaskNode *done_head = NULL;
TaskNode *done_tail = NULL;
pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER; // Protects the done list

volatile int tasks_in_flight = 0; // Supervisor watches this to know when to shutdown
volatile int reader_done = 0;     // Tracks if file parsing is finished

// Shared Timing State
struct timespec last_boost_time;
int global_S_value = 0;

// microsleep helper using nanosleep
static void microsleep(unsigned int usecs) {
    struct timespec ts;
    ts.tv_sec = usecs / USEC_PER_SEC;
    ts.tv_nsec = (usecs % USEC_PER_SEC) * NANOS_PER_USEC;

    do {
    } while (nanosleep(&ts, &ts) == -1);
}


// Initialize the MLFQ and its synchronization tools
void mlfq_init(MLFQ *mlfq) {
    for (int i = 0; i < NUM_PRIORITY_LEVELS; i++) {
        mlfq->queues[i].head = NULL;
        mlfq->queues[i].tail = NULL;
    }

    // Setting up the threading tools for later
    if (pthread_mutex_init(&mlfq->lock, NULL) != 0) {
        perror("Mutex init failed");
        exit(1);
    }
    if (pthread_cond_init(&mlfq->task_available, NULL) != 0) {
        perror("Cond init failed");
        exit(1);
    }
}

// Enqueue a task into the correct priority queue
void mlfq_enqueue(MLFQ *mlfq, Task *t) {
    // Safety check to keep priority within bounds (0 to 3)
    if (t->priority < 0) t->priority = 0;
    if (t->priority >= NUM_PRIORITY_LEVELS) t->priority = NUM_PRIORITY_LEVELS - 1;

    TaskNode *node = malloc(sizeof(TaskNode));
    if (!node) {
        perror("Memory allocation failed");
        exit(1);
    }
    node->task = t;
    node->next = NULL;

    TaskQueue *q = &mlfq->queues[t->priority];

    if (q->head == NULL) {
        q->head = node;
        q->tail = node;
    } else {
        q->tail->next = node;
        q->tail = node;
    }
}

// Dequeue the highest priority task available
Task* mlfq_dequeue(MLFQ *mlfq) {
    // Scan from the highest priority (0) down to lowest (3)
    for (int i = 0; i < NUM_PRIORITY_LEVELS; i++) {
        TaskQueue *q = &mlfq->queues[i];

        if (q->head != NULL) {
            TaskNode *temp = q->head;
            Task *t = temp->task;

            q->head = q->head->next;
            if (q->head == NULL) {
                q->tail = NULL;
            }

            free(temp); // Free the node, but return the task pointer
            return t;
        }
    }
    return NULL; // All queues are empty
}

// Returns 1 if all queues are empty, 0 otherwise
int mlfq_is_empty(MLFQ *mlfq) {
    for (int i = 0; i < NUM_PRIORITY_LEVELS; i++) {
        if (mlfq->queues[i].head != NULL) {
            return 0;
        }
    }
    return 1;
}

// The task the Reader thread performs
void* readerRoutine(void* arg) {
    char* filename = (char*)arg;

    FILE *fp = fopen(filename, "r");
    if (!fp) {
        perror("Error opening task file");
        exit(1);
    }

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\n")] = 0; // Strip newline
        if (strlen(line) == 0) continue;

        if (strncmp(line, "DELAY", 5) == 0) {
            int delay_ms;
            sscanf(line, "DELAY %d", &delay_ms);
            printf("[READER] Pausing for %d ms...\n", delay_ms);
            // DELAY is in milliseconds, microsleep needs microseconds
            microsleep(delay_ms * 1000);
        } else {
            Task *t = calloc(1, sizeof(Task));
            sscanf(line, "%s %d %d %d", t->name, &t->type, &t->remaining_time, &t->odds_of_io);

            t->total_time = t->remaining_time;
            t->priority = 0;
            t->time_at_level = 0;
            t->has_run = 0;
            t->is_delay = 0;

            // Record exact arrival time for later
            clock_gettime(CLOCK_REALTIME, &t->arrival_time);

            // Lock the queue, enqueue, wake a CPU, unlock
            pthread_mutex_lock(&scheduler.lock);
            mlfq_enqueue(&scheduler, t);
            pthread_cond_signal(&scheduler.task_available);
            pthread_mutex_unlock(&scheduler.lock);
        }
    }

    fclose(fp);

    // Tell the supervisor and CPUs that the file is fully read
    pthread_mutex_lock(&scheduler.lock);
    reader_done = 1;
    pthread_cond_broadcast(&scheduler.task_available);
    pthread_mutex_unlock(&scheduler.lock);

    printf("[READER] Finished parsing file. Exiting.\n");
    return NULL;
}

// Calculate the difference between two timespecs in microseconds
static long calc_time_diff_usec(struct timespec start, struct timespec end) {
    long seconds = end.tv_sec - start.tv_sec;
    long nanoseconds = end.tv_nsec - start.tv_nsec;
    return (seconds * USEC_PER_SEC) + (nanoseconds / NANOS_PER_USEC);
}

// Move all tasks from queues 1-3 into queue 0 and reset their time_at_level
void mlfq_boost_all(MLFQ *mlfq) {
    for (int i = 1; i < NUM_PRIORITY_LEVELS; i++) {
        TaskQueue *q = &mlfq->queues[i];

        while (q->head != NULL) {
            // Pop node from the current queue
            TaskNode *temp = q->head;
            q->head = q->head->next;
            if (q->head == NULL) {
                q->tail = NULL;
            }

            // Update the task properties
            Task *t = temp->task;
            t->priority = 0;
            t->time_at_level = 0;

            // Push the node directly into queue 0
            TaskQueue *q0 = &mlfq->queues[0];
            temp->next = NULL;
            if (q0->head == NULL) {
                q0->head = q0->tail = temp;
            } else {
                q0->tail->next = temp;
                q0->tail = temp;
            }
        }
    }
}
// helper function to free the parsed list
void free_task_list(TaskNode *head) {
    TaskNode *current = head;
    while (current != NULL) {
        TaskNode *next = current->next;
        free(current->task);
        free(current);
        current = next;
    }
}
// The task the CPU thread performs
void* cpuRoutine(void* arg) {
    cpuArgs* args = (cpuArgs*)arg;
    int myId = args->id;
    free(args); // Clean up the argument struct

    printf("CPU %d: Online and ready.\n", myId);

    // Thread-safe random seed for this specific CPU
    unsigned int seed = time(NULL) ^ myId;

    // 1. Work Loop: check our specific keepAlive flag
    while (cpuKeepAliveFlags[myId]) {
        pthread_mutex_lock(&scheduler.lock);

        // Wait if queue is empty. We wake up if a task arrives OR if supervisor says stop.
        while (mlfq_is_empty(&scheduler) && cpuKeepAliveFlags[myId]) {
            pthread_cond_wait(&scheduler.task_available, &scheduler.lock);
        }

        // If we woke up because we were told to die, unlock and break
        if (!cpuKeepAliveFlags[myId] && mlfq_is_empty(&scheduler)) {
            pthread_mutex_unlock(&scheduler.lock);
            break;
        }

        // Boost Check: Only the thread that acquires the lock checks and executes this
        struct timespec current_time;
        clock_gettime(CLOCK_REALTIME, &current_time);
        if (calc_time_diff_usec(last_boost_time, current_time) >= global_S_value) {
            mlfq_boost_all(&scheduler);
            last_boost_time = current_time;
        }

        // Dequeue task and update in-flight counter
        Task *t = mlfq_dequeue(&scheduler);
        if (t) {
            tasks_in_flight++;
        }

        pthread_mutex_unlock(&scheduler.lock);

        if (!t) continue; // Safety check
        // record first run time for report
        if (t->has_run == 0) {
            clock_gettime(CLOCK_REALTIME, &t->first_run_time);
            t->has_run = 1;
        }


        int run_duration = QUANTUM;
        if (t->remaining_time < run_duration) run_duration = t->remaining_time;

        if ((rand_r(&seed) % 100) < t->odds_of_io) {
            if (run_duration > 0) run_duration = rand_r(&seed) % (run_duration + 1);
        }

        microsleep(run_duration);

        t->remaining_time -= run_duration;
        t->time_at_level += run_duration;

        pthread_mutex_lock(&scheduler.lock);
        tasks_in_flight--;

        if (t->remaining_time <= 0) {
            clock_gettime(CLOCK_REALTIME, &t->completion_time);
            printf("[CPU %d DONE] Task: %-15s | Final Prio: %d\n", myId, t->name, t->priority);

            pthread_mutex_unlock(&scheduler.lock);

            // Add to done list using its own specific lock
            pthread_mutex_lock(&done_lock);
            TaskNode *node = malloc(sizeof(TaskNode));
            node->task = t;
            node->next = NULL;
            if (!done_head) done_head = done_tail = node;
            else { done_tail->next = node; done_tail = node; }
            pthread_mutex_unlock(&done_lock);
        } else {
            if (t->time_at_level >= TIME_ALLOTMENT) {
                if (t->priority < NUM_PRIORITY_LEVELS - 1) t->priority++;
                t->time_at_level = 0;
            }
            mlfq_enqueue(&scheduler, t);
            pthread_cond_signal(&scheduler.task_available); // Wake up another CPU if one is sleeping
            pthread_mutex_unlock(&scheduler.lock);
        }
    }

    // 2. Cleanup and Exit
    printf("CPU %d: Shutting down.\n", myId);
    return NULL;
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        printf("Usage: %s <num_cpus> <S_value_usecs> <task_filename>\n", argv[0]);
        exit(1);
    }

    int numCpus = atoi(argv[1]);
    int sValue = atoi(argv[2]);
    char *taskFilename = argv[3];

    printf("Number of CPUs: %d\n", numCpus);
    printf("S value (microseconds): %d\n", sValue);
    printf("Task filename: %s\n", taskFilename);



    // MLFQ Loop
    printf("Parsing tasks from: %s\n", taskFilename);
    mlfq_init(&scheduler);
    global_S_value = sValue;
    reader_done = 0; // The reader is now active!

    printf("\nStarting Multi-Threaded MLFQ with %d CPUs...\n", numCpus);
    clock_gettime(CLOCK_REALTIME, &last_boost_time);

    // 1. Spawn the Reader thread
    pthread_t readerThread;
    if (pthread_create(&readerThread, NULL, readerRoutine, (void*)taskFilename) != 0) {
        perror("Failed to create reader thread");
        exit(1);
    }

    // 2. Spin up the CPU threads
    for (int i = 0; i < numCpus; i++) {
        cpuArgs* args = malloc(sizeof(cpuArgs));
        args->id = i;
        cpuKeepAliveFlags[i] = 1;
        if (pthread_create(&cpuThreads[i], NULL, cpuRoutine, args) != 0) {
            perror("Failed to create CPU thread");
            exit(1);
        }
    }

    // 2. Supervisor Loop: Wait until everything is completely finished
    while (1) {
        pthread_mutex_lock(&scheduler.lock);
        int empty = mlfq_is_empty(&scheduler);
        int in_flight = tasks_in_flight;
        int is_reader_finished = reader_done; // Read this safely inside the lock!
        pthread_mutex_unlock(&scheduler.lock);

        if (is_reader_finished && empty && in_flight == 0) {
            break; // All work is done!
        }
        // Supervisor sleeps while CPUs work
        microsleep(100000); // 100ms
    }

    // 3. Scale down to 0 to join everyone
    printf("\nSupervisor: All work complete. Joining CPUs...\n");

    // Lock the mutex BEFORE changing flags and broadcasting!
    pthread_mutex_lock(&scheduler.lock);
    for (int i = 0; i < numCpus; i++) {
        cpuKeepAliveFlags[i] = 0;
    }
    pthread_cond_broadcast(&scheduler.task_available);
    pthread_mutex_unlock(&scheduler.lock);

    // Now safely join
    for (int i = 0; i < numCpus; i++) {
        pthread_join(cpuThreads[i], NULL);
    }
    pthread_join(readerThread, NULL);

    printf("Supervisor: All threads exited. Simulation successful.\n");
    long total_turnaround[4] = {0};
    long total_response[4] = {0};
    int type_counts[4] = {0};

    TaskNode *curr = done_head;
    while (curr != NULL) {
        Task *t = curr->task;
        long turnaround = calc_time_diff_usec(t->arrival_time, t->completion_time);
        long response = calc_time_diff_usec(t->arrival_time, t->first_run_time);

        if (t->type >= 0 && t->type < 4) {
            total_turnaround[t->type] += turnaround;
            total_response[t->type] += response;
            type_counts[t->type]++;
        }
        curr = curr->next;
    }

    printf("\nUsing mlfq with %d CPUs.\n\n", numCpus);

    printf("Average turnaround time per type:\n");
    for (int i = 0; i < 4; i++) {
        if (type_counts[i] > 0) {
            printf("    Type %d: %ld usec\n", i, total_turnaround[i] / type_counts[i]);
        } else {
            printf("    Type %d: N/A\n", i);
        }
    }

    printf("\nAverage response time per type:\n");
    for (int i = 0; i < 4; i++) {
        if (type_counts[i] > 0) {
            printf("    Type %d: %ld usec\n", i, total_response[i] / type_counts[i]);
        } else {
            printf("    Type %d: N/A\n", i);
        }
    }

    // Clean up memory
    free_task_list(done_head);
    return 0;
}
