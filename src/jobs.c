/* Job table and durability (Feruzbek): implement synchronized job records,
 * centralized state/result updates, ID allocation, journal serialization and
 * replay. Append each change before applying it; keep completed output in
 * per-job files so fetch still works after a server restart.
 */
#include "jobs.h"

pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;
