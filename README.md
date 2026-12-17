# Team Number: 9

## Team Members
- AZIMBOYEV ISFANDIYOR
- ASRARXANOV ASADBEK
- AXMEDOV FERUZBEK
- BAXTIYOROV BOTIRXO'JA
- AZIZOV ABRORXON

## Team Leader
**Asadbek Asrarxanov**

## Components Distribution

1. **Protocol and Client** — Asadbek Asrarxanov
2. **Scheduler and Policy** — Isfandiyor Azimboyev
3. **Worker and Limits** — Botir Baxtiyorov
4. **Durability and Recovery** — Feruzbek Axmedov
5. **Operations and Report** — Abror Azizov
5. **Testing and load** — Abror Azizov

## Repository Structure

```text
team9/
├── README.md           # Team number, leader, and component ownership
├── Makefile            # Builds ./server, ./worker, ./client; includes make clean
├── .gitignore          # Excludes server, worker, client, and *.o
├── report.pdf          # Final report (maximum 4 pages)
│
├── src/
│   ├── common.h/c        # TEAM define, limits (MAX_LINE, MAX_OUT), shared types
│   ├── net.h           # Provided by professor
│   ├── shared_mem.h    # Provided by professor
│   ├── thread.h        # Provided by professor
│   ├── journal.h       # Provided by professor
│   ├── shed.h          # Queue and scheduler (2)
│   ├── shed.c          # Scheduler implementation (2)
│   ├── jobs.h          # Job table and job-related declarations (4)
│   ├── jobs.c          # Job table, job_set_state(), serialization (4)
│   ├── client.c        # Four verbs, ID prefix parsing/printing (1)
│   ├── server.c        # Accept loop, per-client handling, SIGTERM (1, 2, 4)
│   └── worker.c        # run_job(), timers, kill(-pid), reaper, SIGTERM (3)
│
├── tests/
│   ├── test_jobs.c          # Job table, journal, and recovery checks
│   ├── worker_fake_server.py # Worker protocol and execution checks
│   └── worker_fds.py        # Worker descriptor and child cleanup check
│
└── docs/
    ├── protocol.md          # Wire protocol specification
    └── ... Term Project Details documents
```
