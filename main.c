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

int tasks_in_flight = 0; // Supervisor watches this to know when to shutdown
int reader_done = 0;     // Tracks if file parsing is finished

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

TaskNode* parse_tasks(const char* filename) {
    FILE *fp = fopen(filename, "r");
    if (!fp) {
        perror("Error opening task file");
        exit(1);
    }
    TaskNode *head = NULL;
    TaskNode *tail = NULL;
    char line[MAX_NAME_LEN];
    while (fgets(line, sizeof(line), fp)) {
        // strip newline character
        line[strcspn(line, "\n")] = 0;
        // skip empty lines
        if (strlen(line) == 0) {
            continue;
        }
        Task *t = calloc(1, sizeof(Task));
        if (!t) {
            perror("Error allocating memory for Task");
            exit(1);
        }
        // check if line is delay marker
        if (strncmp(line, "DELAY", 5) == 0) {
            t->is_delay = 1;
            sscanf(line, "DELAY %d", &t->delay_time);
        } else {
            t->is_delay = 0;
            sscanf(line, "%s %d %d %d", t->name, &t->type, &t->remaining_time, &t->odds_of_io);
            t->total_time = t->remaining_time;
            t->priority = 0;
            t->time_at_level = 0;
            t->has_run = 0;
        }
        TaskNode *node = malloc(sizeof(TaskNode));
        if (!node) {
            perror("Error allocating memory for TaskNode");
            exit(1);
        }
        node->task = t;
        node->next = NULL;

        // append to list
        if (!head) {
            head = tail = node;
        } else {
            tail->next = node;
            tail = node;
        }
    }
    fclose(fp);
    return head;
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

    // suppress unused warnings for now
    (void)microsleep;
    (void)sValue;
    (void)numCpus;

    // //-- Task Parser Test ---------------------------------------------------------------
    // printf("Parsing tasks from: %s\n\n", taskFilename);
    // TaskNode *parsed_list = parse_tasks(taskFilename);
    // TaskNode *current = parsed_list;
    //
    // // Print to verify correctness
    // while (current != NULL) {
    //     if (current->task->is_delay) {
    //         printf("[MARKER] DELAY for %d ms\n", current->task->delay_time);
    //     } else {
    //         printf("[TASK] Name: %s | Type: %d | Length: %d | IO_Odds: %d\n",
    //                current->task->name,
    //                current->task->type,
    //                current->task->remaining_time,
    //                current->task->odds_of_io);
    //     }
    //     current = current->next;
    // }

    // //-- MLFQ Setup test Test ---------------------------------------------------------------
    // printf("Parsing tasks from: %s\n", taskFilename);
    // TaskNode *parsed_list = parse_tasks(taskFilename);
    //
    // MLFQ scheduler;
    // mlfq_init(&scheduler);
    //
    // // Load tasks into the MLFQ
    // TaskNode *current = parsed_list;
    // int task_counter = 0;
    //
    // while (current != NULL) {
    //     if (!current->task->is_delay) {
    //         // For testing: artificially assign priorities so we can see if dequeue grabs priority 0 first
    //         current->task->priority = task_counter % NUM_PRIORITY_LEVELS;
    //         mlfq_enqueue(&scheduler, current->task);
    //         task_counter++;
    //     }
    //     current = current->next;
    // }
    //
    // printf("\nDequeueing tasks (Should print all Priority 0, then 1, 2, 3):\n");
    // while (!mlfq_is_empty(&scheduler)) {
    //     Task *t = mlfq_dequeue(&scheduler);
    //     if (t) {
    //         printf("[DEQUEUED] Prio: %d | Name: %s | Length: %d\n", t->priority, t->name, t->remaining_time);
    //     }
    // }

    // MLFQ Loop
    printf("Parsing tasks from: %s\n", taskFilename);
    TaskNode *parsed_list = parse_tasks(taskFilename);

    MLFQ scheduler;
    mlfq_init(&scheduler);

    // 1. Load all non-DELAY tasks into Priority 0
    TaskNode *current = parsed_list;
    while (current != NULL) {
        if (!current->task->is_delay) {
            current->task->priority = 0;
            current->task->time_at_level = 0;
            mlfq_enqueue(&scheduler, current->task);
        }
        current = current->next;
    }
TaskNode *temp;
    while (parsed_list != NULL) {
        temp = parsed_list;
        parsed_list = parsed_list->next;
        free(temp); // Freeing the node wrapper, NOT the task
    }

    // Set up a Done List to collect finished tasks
    TaskNode *done_head = NULL;
    TaskNode *done_tail = NULL;

    // Seed random number generator for I/O odds
    srand(time(NULL));

    printf("\nStarting Single-Threaded MLFQ Simulation...\n");

    // 2. The Scheduling Loop
    struct timespec last_boost_time, current_time;
    clock_gettime(CLOCK_REALTIME, &last_boost_time);

    while (!mlfq_is_empty(&scheduler)) {
        // Check if it's time for a priority boost
        clock_gettime(CLOCK_REALTIME, &current_time);
        if (calc_time_diff_usec(last_boost_time, current_time) >= sValue) {
            mlfq_boost_all(&scheduler);
            last_boost_time = current_time; // Reset the boost timer
            // Optional: comment out this print later if it clutters the final output
            printf("[BOOST] S-Value reached! All tasks bumped to Priority 0.\n");
        }

        Task *t = mlfq_dequeue(&scheduler);
        if (!t) continue; // Safety check

        // Figure out how long we *want* to run
        int run_duration = QUANTUM;
        if (t->remaining_time < run_duration) {
            run_duration = t->remaining_time;
        }

        // Determine if task yields early for I/O
        int random_val = rand() % 100; // 0 to 99
        if (random_val < t->odds_of_io) {
            if (run_duration > 0) {
                run_duration = rand() % (run_duration + 1);
            }
        }

        // Simulate doing the work
        microsleep(run_duration);

        // Update task stats
        t->remaining_time -= run_duration;
        t->time_at_level += run_duration;

        // 3. Process the outcome of the run
        if (t->remaining_time <= 0) {
            // Task is completely finished
            printf("[DONE] Task: %-15s | Final Prio: %d\n", t->name, t->priority);

            TaskNode *node = malloc(sizeof(TaskNode));
            node->task = t;
            node->next = NULL;
            if (!done_head) {
                done_head = done_tail = node;
            } else {
                done_tail->next = node;
                done_tail = node;
            }
        } else {
            // Task is not done. Check if it needs demotion
            if (t->time_at_level >= TIME_ALLOTMENT) {
                if (t->priority < NUM_PRIORITY_LEVELS - 1) {
                    t->priority++;
                }
                t->time_at_level = 0; // Reset time at new level
            }
            // Put it back in the MLFQ
            mlfq_enqueue(&scheduler, t);
        }
    }

    printf("\nAll tasks completed successfully!\n");

    // Clean up the done list memory
    free_task_list(done_head);

    return 0;
}
