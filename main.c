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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NANOS_PER_USEC 1000
#define USEC_PER_SEC   1000000

#define MAX_NAME_LEN 64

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

// microsleep helper using nanosleep
static void microsleep(unsigned int usecs) {
    struct timespec ts;
    ts.tv_sec = usecs / USEC_PER_SEC;
    ts.tv_nsec = (usecs % USEC_PER_SEC) * NANOS_PER_USEC;

    do {
    } while (nanosleep(&ts, &ts) == -1);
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

    return 0;
}
