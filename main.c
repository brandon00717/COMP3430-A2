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

// Calculate the difference between two timespecs in microseconds
static long calc_time_diff_usec(struct timespec start, struct timespec end) {
    long seconds = end.tv_sec - start.tv_sec;
    long nanoseconds = end.tv_nsec - start.tv_nsec;
    return (seconds * USEC_PER_SEC) + (nanoseconds / NANOS_PER_USEC);
}

// Drain all tasks from a lower queue into queue 0, resetting their priority
static void drain_queue_to_top(MLFQ *mlfq, int level) {
    TaskQueue *src = &mlfq->queues[level];
    TaskQueue *dst = &mlfq->queues[0];
    while (src->head != NULL) {
        TaskNode *node = src->head;
        src->head = src->head->next;
        if (src->head == NULL) src->tail = NULL;
        node->task->priority = 0;
        node->task->time_at_level = 0;
        node->next = NULL;
        if (dst->head == NULL) dst->head = dst->tail = node;
        else { dst->tail->next = node; dst->tail = node; }
    }
}

// Move all tasks from queues 1-3 into queue 0
void mlfq_boost_all(MLFQ *mlfq) {
    for (int i = 1; i < NUM_PRIORITY_LEVELS; i++) {
        drain_queue_to_top(mlfq, i);
    }
}

// Helper function to free the parsed list
void free_task_list(TaskNode *head) {
    TaskNode *current = head;
    while (current != NULL) {
        TaskNode *next = current->next;
        free(current->task);
        free(current);
        current = next;
    }
}

// Parse a task line and enqueue it into the scheduler
static void parse_and_submit_task(const char *line) {
    Task *t = calloc(1, sizeof(Task));
    sscanf(line, "%s %d %d %d", t->name, &t->type, &t->remaining_time, &t->odds_of_io);
    t->total_time = t->remaining_time;
    t->priority = 0;
    t->time_at_level = 0;
    t->has_run = 0;
    t->is_delay = 0;
    clock_gettime(CLOCK_REALTIME, &t->arrival_time);
    pthread_mutex_lock(&scheduler.lock);
    mlfq_enqueue(&scheduler, t);
    pthread_cond_signal(&scheduler.task_available);
    pthread_mutex_unlock(&scheduler.lock);
}

// Signal that the reader thread has finished parsing the file
static void signal_reader_complete(void) {
    pthread_mutex_lock(&scheduler.lock);
    reader_done = 1;
    pthread_cond_broadcast(&scheduler.task_available);
    pthread_mutex_unlock(&scheduler.lock);
}

// Process a single line from the input file (DELAY or task)
static void process_input_line(const char *line) {
    if (strncmp(line, "DELAY", 5) == 0) {
        int delay_ms;
        sscanf(line, "DELAY %d", &delay_ms);
        //printf("[READER] Pausing for %d ms...\n", delay_ms);
        // DELAY is in milliseconds, microsleep needs microseconds
        microsleep(delay_ms * 1000);
    } else {
        parse_and_submit_task(line);
    }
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
        line[strcspn(line, "\n")] = 0;
        if (strlen(line) == 0) continue;
        process_input_line(line);
    }
    fclose(fp);
    signal_reader_complete();
    //printf("[READER] Finished parsing file. Exiting.\n");
    return NULL;
}

// Check if priority boost is needed and execute it (called while holding lock)
static void check_priority_boost(void) {
    struct timespec current_time;
    clock_gettime(CLOCK_REALTIME, &current_time);
    if (calc_time_diff_usec(last_boost_time, current_time) >= global_S_value) {
        mlfq_boost_all(&scheduler);
        last_boost_time = current_time;
    }
}

// Simulate running a task for one quantum, returns actual run duration
static int simulate_task_quantum(Task *t, unsigned int *seed) {
    int run_duration = QUANTUM;
    if (t->remaining_time < run_duration) run_duration = t->remaining_time;
    if ((rand_r(seed) % 100) < t->odds_of_io) {
        if (run_duration > 0) run_duration = rand_r(seed) % (run_duration + 1);
    }
    microsleep(run_duration);
    return run_duration;
}

// Add a completed task to the done list
static void add_to_done_list(Task *t) {
    pthread_mutex_lock(&done_lock);
    TaskNode *node = malloc(sizeof(TaskNode));
    node->task = t;
    node->next = NULL;
    if (!done_head) done_head = done_tail = node;
    else { done_tail->next = node; done_tail = node; }
    pthread_mutex_unlock(&done_lock);
}

// Handle task after quantum: complete it or re-enqueue with priority adjustment
static void handle_post_quantum(Task *t, int cpuId) {
    pthread_mutex_lock(&scheduler.lock);
    tasks_in_flight--;
    if (t->remaining_time <= 0) {
        clock_gettime(CLOCK_REALTIME, &t->completion_time);
        //long turnaround = calc_time_diff_usec(t->arrival_time, t->completion_time);
        //long response = calc_time_diff_usec(t->arrival_time, t->first_run_time);
        //printf("[CPU %d]: Task %s, Type: %d, Turnaround: %ld usec, Response: %ld usec\n",
               //cpuId, t->name, t->type, turnaround, response);
        (void) cpuId;
        pthread_mutex_unlock(&scheduler.lock);
        add_to_done_list(t);
    } else {
        if (t->time_at_level >= TIME_ALLOTMENT) {
            if (t->priority < NUM_PRIORITY_LEVELS - 1) {
                //printf("Task %s demoted to priority %d, Max %d usec allotted time used\n",
                //       t->name, t->priority + 1, TIME_ALLOTMENT);
                t->priority++;
            }
            t->time_at_level = 0;
        }
        mlfq_enqueue(&scheduler, t);
        pthread_cond_signal(&scheduler.task_available);
        pthread_mutex_unlock(&scheduler.lock);
    }
}

// Wait for a task from the scheduler, sets should_exit if thread should terminate
static Task* cpu_acquire_task(int myId, int *should_exit) {
    *should_exit = 0;
    pthread_mutex_lock(&scheduler.lock);
    while (mlfq_is_empty(&scheduler) && cpuKeepAliveFlags[myId]) {
        pthread_cond_wait(&scheduler.task_available, &scheduler.lock);
    }
    if (!cpuKeepAliveFlags[myId] && mlfq_is_empty(&scheduler)) {
        pthread_mutex_unlock(&scheduler.lock);
        *should_exit = 1;
        return NULL;
    }
    check_priority_boost();
    Task *t = mlfq_dequeue(&scheduler);
    if (t) tasks_in_flight++;
    pthread_mutex_unlock(&scheduler.lock);
    return t;
}

// Run one quantum on a task: record first run, simulate, then complete or re-enqueue
static void execute_task_quantum(Task *t, unsigned int *seed, int cpuId) {
    if (t->has_run == 0) {
        clock_gettime(CLOCK_REALTIME, &t->first_run_time);
        t->has_run = 1;
    }
    //printf("CPU %d: %s, Priority: %d, Time Remaining: %d\n",
           //cpuId, t->name, t->priority, t->remaining_time);
    int run_duration = simulate_task_quantum(t, seed);
    t->remaining_time -= run_duration;
    t->time_at_level += run_duration;
    handle_post_quantum(t, cpuId);
}

// The task the CPU thread performs
void* cpuRoutine(void* arg) {
    cpuArgs* args = (cpuArgs*)arg;
    int myId = args->id;
    free(args);
    //printf("CPU %d: Online and ready.\n", myId);
    unsigned int seed = time(NULL) ^ myId;
    while (cpuKeepAliveFlags[myId]) {
        int should_exit;
        Task *t = cpu_acquire_task(myId, &should_exit);
        if (should_exit) break;
        if (!t) continue;
        execute_task_quantum(t, &seed, myId);
    }
    //printf("CPU %d: Shutting down.\n", myId);
    return NULL;
}

// Parse and validate command line arguments
static void parse_arguments(int argc, char *argv[], int *numCpus, int *sValue, char **taskFilename) {
    if (argc != 4) {
        printf("Usage: %s <num_cpus> <S_value_usecs> <task_filename>\n", argv[0]);
        exit(1);
    }
    *numCpus = atoi(argv[1]);
    *sValue = atoi(argv[2]);
    *taskFilename = argv[3];
    printf("Number of CPUs: %d\n", *numCpus);
    printf("S value (microseconds): %d\n", *sValue);
    printf("Task filename: %s\n", *taskFilename);
}

// Spawn reader thread and CPU worker threads
static void spawn_threads(int numCpus, char *taskFilename, pthread_t *readerThread) {
    if (pthread_create(readerThread, NULL, readerRoutine, (void*)taskFilename) != 0) {
        perror("Failed to create reader thread");
        exit(1);
    }
    for (int i = 0; i < numCpus; i++) {
        cpuArgs* args = malloc(sizeof(cpuArgs));
        args->id = i;
        cpuKeepAliveFlags[i] = 1;
        if (pthread_create(&cpuThreads[i], NULL, cpuRoutine, args) != 0) {
            perror("Failed to create CPU thread");
            exit(1);
        }
    }
}

// Wait until all tasks are processed
static void supervisor_wait_loop(void) {
    while (1) {
        pthread_mutex_lock(&scheduler.lock);
        int empty = mlfq_is_empty(&scheduler);
        int in_flight = tasks_in_flight;
        int is_reader_finished = reader_done;
        pthread_mutex_unlock(&scheduler.lock);
        if (is_reader_finished && empty && in_flight == 0) break;
        microsleep(100000);
    }
}

// Signal all CPU threads to stop and join all threads
static void shutdown_threads(int numCpus, pthread_t readerThread) {
    printf("\nSupervisor: All work complete. Joining CPUs...\n");
    pthread_mutex_lock(&scheduler.lock);
    for (int i = 0; i < numCpus; i++) {
        cpuKeepAliveFlags[i] = 0;
    }
    pthread_cond_broadcast(&scheduler.task_available);
    pthread_mutex_unlock(&scheduler.lock);
    for (int i = 0; i < numCpus; i++) {
        pthread_join(cpuThreads[i], NULL);
    }
    pthread_join(readerThread, NULL);
    printf("Supervisor: All threads exited. Simulation successful.\n");
}

// Print average time stats for a given metric across task types
static void print_time_stats(const char *label, long totals[], int counts[]) {
    printf("Average %s time per type:\n", label);
    for (int i = 0; i < 4; i++) {
        if (counts[i] > 0)
            printf("    Type %d: %ld usec\n", i, totals[i] / counts[i]);
        else
            printf("    Type %d: N/A\n", i);
    }
}

// Calculate and print average turnaround and response times per task type
static void print_report(int numCpus) {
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
    print_time_stats("turnaround", total_turnaround, type_counts);
    print_time_stats("response", total_response, type_counts);
}

int main(int argc, char *argv[]) {
    int numCpus, sValue;
    char *taskFilename;
    parse_arguments(argc, argv, &numCpus, &sValue, &taskFilename);
    printf("Parsing tasks from: %s\n", taskFilename);
    mlfq_init(&scheduler);
    global_S_value = sValue;
    reader_done = 0;
    printf("\nStarting Multi-Threaded MLFQ with %d CPUs...\n", numCpus);
    clock_gettime(CLOCK_REALTIME, &last_boost_time);
    pthread_t readerThread;
    spawn_threads(numCpus, taskFilename, &readerThread);
    supervisor_wait_loop();
    shutdown_threads(numCpus, readerThread);
    print_report(numCpus);
    free_task_list(done_head);
    return 0;
}
