# COMP 3430 Assignment 2 - MLFQ Scheduler
**Name:** Brandon Narine  
**Student Number:** 7894367

## Compilation and Execution
To compile the scheduler simulator, run:
`make`

To run the simulator, use the following format:
`./a2q1 <num_cpus> <S_value_usecs> <task_filename>`

Example:
`./a2q1 4 3200 tasks2.txt`

The task file used for report `tasks2.txt` is also included in submission

---

## Experiment Results (Turnaround / Response Time in µs)

### 1 CPU
| S Value | Type 0 (Short) | Type 1 (Med) | Type 2 (Long) | Type 3 (I/O) |
|---------|----------------|--------------|---------------|--------------|
| 200     | 80616 / 2056   | 203820 / 1070 | 1222399 / 1676| 1025256 / 1296|
| 800     | 80261 / 2069   | 202267 / 1039 | 1217031 / 1631| 1020606 / 1271|
| 1600    | 83471 / 2103   | 204591 / 1040 | 1217420 / 1657| 1013335 / 1281|
| 3200    | 82978 / 2048   | 207673 / 1051| 1223325 / 1669| 1013694 / 1282|

### 2 CPUs
| S Value | Type 0 (Short) | Type 1 (Med) | Type 2 (Long) | Type 3 (I/O) |
|---------|----------------|--------------|---------------|--------------|
| 200     | 38266 / 948    | 95465 / 504  | 604589 / 779  | 507614 / 609  |
| 800     | 37813 / 967    | 95616 / 530  | 604617 / 815  | 506131 / 626  |
| 1600    | 38568 / 953    | 96158 / 507  | 605216 / 787  | 504385 / 608  |
| 3200    | 39684 / 908    | 97619 / 496  | 609527 / 768  | 497520 / 588  |

### 8 CPUs
| S Value | Type 0 (Short) | Type 1 (Med) | Type 2 (Long) | Type 3 (I/O) |
|---------|----------------|--------------|---------------|--------------|
| 200     | 8970 / 177     | 24207 / 138  | 152190 / 175  | 125027 / 130  |
| 800     | 9096 / 158     | 24107 / 144  | 154432 / 153  | 122270 / 126  |
| 1600    | 9161 / 171     | 24109 / 130  | 153673 / 171  | 123255 / 151  |
| 3200    | 8950 / 177     | 24677 / 172  | 155153 / 177  | 121646 / 161  |

---

## Analysis Questions

**1. How does S affect turnaround/response time? Are the differences what you expect as S changes? As the number of CPUs changes?**
As expected, increasing the number of CPUs drastically improves both turnaround and response times across all task types. For example, the turnaround time for Type 2 (Long) tasks dropped from roughly 1.2 seconds on 1 CPU to about 150 milliseconds on 8 CPUs, demonstrating near-linear scaling as queue bottlenecks were removed.

The S value had a more subtle, but expected, impact. A lower S value (e.g., 200) means frequent priority boosts. While this prevents starvation for longer tasks, it slightly harms the turnaround time of shorter tasks (Type 0) because they are constantly forced to share the Priority 0 queue with CPU-heavy tasks that were artificially boosted. Conversely, larger S values (e.g., 3200) let shorter tasks finish slightly faster because the longer tasks stay trapped in Priority 3 for longer periods. Response times remained consistently low across all tests regardless of S, which is the benefit of an MLFQ since all tasks inherently start their first quantum at Priority 0.

**2. Is there a correlation between S and the effect on long-running tasks vs. IO tasks?**
Yes, there is a distinct correlation. I/O tasks (Type 3) frequently yield the CPU early when they simulate I/O operations. Because they rarely exhaust their full 200µs allotment at a given priority level, they naturally remain in the higher priority queues (0 or 1). Therefore, they are largely unaffected by the S priority boost.

Long-running tasks (Type 2), however, consume their entire quantum every time and quickly sink to the bottom queue (Priority 3). They rely entirely on the S boost to get CPU time once the lower queues fill up. The simulation data reflects this: as S increases (meaning fewer boosts), the turnaround time for Type 2 tasks tends to slightly worsen, while Type 3 (I/O) tasks remain highly stable or even improve because they face less competition from boosted long tasks.


## EXTRA: (Not part of the assignment, please don't penalize me if something goes wrong here :) )

- Since it was not explicitly mentioned to implement the debug output like in the demo, i just commented out my debug lines so the output can be cleaner for my simulation
- I will attach my piped output for my simulation to show the actual data used for the analysis, they are text files of the form `<num_cpus>_<S_value_usecs>.txt`
- I will also attach a script i made that ran the experiments automatically to generate the 12 output files i used for the report (just made things easier on my end). 
To run it first ensure that it is set to an executable by running `chmod +x run_experiments.sh`
 then run `./run_experiments.sh`. 
- You can edit the name of the **task** file in line 3 of the script 
- You can also change the **CPU** and **S Value** parameters on lines 5 and 6