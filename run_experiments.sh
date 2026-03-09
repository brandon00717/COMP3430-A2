#!/bin/bash

TASK_FILE="tasks2.txt"

CPUS=(1 2 8)
S_VALUES=(200 800 1600 3200)

echo "Starting automated MLFQ runs for $TASK_FILE..."

for cpu in "${CPUS[@]}"; do
    for s in "${S_VALUES[@]}"; do
        OUTPUT_FILE="${cpu}_${s}.txt"
        echo "Running: ./a2q1 $cpu $s $TASK_FILE -> $OUTPUT_FILE"
        ./a2q1 $cpu $s $TASK_FILE > $OUTPUT_FILE
    done
done

echo "All 12 runs completed! You can now check the output files."