INHA UNIVERSITY IN TASHKENT · OPERATING SYSTEMS 

# Term Project — Details 2 

|BUILDS ON|Term Project Details 1, which stays in force. This sheet adds to it and changes only the<br>four lines listed in §1.|
|---|---|
|INSTRUCTOR<br>ASSISTANT|Yusupov Jalolliddin<br>Shoakbar Murodov|
|UPLOAD|Friday 18 December 2026, 23:59, on eClass, one upload per team. No late upload.|
|FAIR|Monday 21 to Friday 25 December 2026, live, in an online video call. Booking in §6.|
|WORK|In your registered team, with the components declared in your README . md|



## **1. What Part 2 is** 

Everything in Details 1 stays as it is: the four verbs, the five states, the command-line contract and the twelve rows of its §5.4. Part 2 adds **one requirement** : the server remembers its jobs when it is killed and started again (§2 and §3, checked by one new row in §4). _<u>Processes or threads are still your own choice</u>_ <u>,</u> as before. 

Four lines of Details 1 change, all of them in your favour: 

- **No twist cards.** The twist cards announced in Details 1 are ~~cancelled,~~ to keep the logistics simple. Every team builds the same Part 2. 

- **The fair is online and shorter.** Details 1 §6.2 speaks of five minutes of demo. The demo is now <mark>one to two minutes</mark> in a video call, then questions (§6). 

- **Two machines, relaxed.** Details 1 §2 asks for two physical laptops at the fair (this still fine). Two virtual machines on one laptop are now accepted **as well** (§6). 

- **No report template.** Details 1 §6.1 promises a template. 

   - To keep things simple, There is none now: the report uses the six headings of §5. 

## **2. The requirement: no accepted job is lost** 

Today the job table lives only in the server's memory. If the server dies, every job dies with it. Part 2 asks the server to keep a diary: every time it changes a job, it first writes one line describing the change into a file, and only then makes the change and answers. When the server starts again, it reads the file from the top, repeats every line, and the table is back. 

**<mark>The journal.</mark>** <mark>A file you only ever add lines to, at the end, and never change. Each line records one change: "</mark> <mark>`job T12-7 was submitted with this command` ", "</mark> <mark>`job T12-7 is now RUNNING` ".</mark> Reading all the lines in order gives the latest state of every job. Here it is a plain text file called `jobs.log` . 

**<mark>Once the client has printed a job id, that job is never lost,</mark>** 

**<mark>even if the server is killed with kill -9 at any moment and started again on the same port.</mark>** 

Exactly this is required, and nothing more: 

1. The server keeps its journal in the file **`jobs.log` in the directory it was started from** . When `jobs.log` does not exist, the server starts with an empty table. 

2. **Write first, then answer.** The line for a submit is in the journal before the id is sent to the client. The same order holds for every change of state. 

3. After a restart, every job the server ever issued still answers status: 

   - a job that had **finished** keeps its final line ( `DONE 3, KILLED TIMEOUT, CANCELLED, …` ), and fetch still returns its output. Keep each job's output in a file of its own, for example in `out/` , written before the job is journalled as finished; 

TERM PROJECT, DETAILS 2 INHA UNIVERSITY IN TASHKENT | SOC 3010 OPERATING SYSTEMS 

   - a job that was **QUEUED** is still `QUEUED` , and runs when a worker is free; 

   - a job that was **RUNNING** goes back to `QUEUED` and runs again from the start; 

   - new ids continue after the old ones: an id is never issued twice. 

4. **The worker may be restarted by hand.** When the server is killed, stop the worker with `kill -TERM` (it kills its jobs and exits, as Details 1 §4.4 already asks) and start it again after the server. It does not have to reconnect by itself. 

A job may therefore run twice: once before the crash, perhaps half way, and once after. For `echo hello` that is harmless. For some commands it is not, and your report names one (§5). 

|Server, at start:<br>r = journal_read_open("jobs.log")<br>while journal_next(r, line):<br>apply(line)<br>-- changes the<br>table<br>every RUNNING job becomes QUEUED<br>j = journal_open("jobs.log")<br>listen, accept, serve-- only now|Server, on every change of state:<br>set_state(job, new):<br>line = text of the change<br>journal_append(j, line)-- first<br>apply(line)<br>-- then<br>answer the client<br>-- last|
|---|---|



**3. journal.h (we have a separate lecture on this topic, but feel free to proceed with this tutorial in the meantime)** 

Like `net.h` , this header is given to you. Download **`journal.h`** from eClass, copy it into `src/` unchanged, and `#include "journal.h"` in the server. 

It needs nothing beyond build-essential; do not add `-std=c99` to your flags. 

|**Call**|**What it does**|**Returns**|
|---|---|---|
|`journal_open(path)`|Opens the journal for adding lines,<br>creating it if needed. A half-written<br>last line, left by a server that died<br>while writing, is cut off first.|a descriptor, or -1|
|`journal_append(fd, line)`|Adds one line (give it without \n, at<br>most 4095 bytes) and waits until it<br>is on the disk.|0 when the line is safe, -1 if not|
|`journal_next(fd, line, size)`|Reads the next complete line into<br>line.|1 with a line, 0 at the end|
|`journal_read_open(path), `<br>`journal_read_close(fd)`|Open and close the journal for<br>reading, once, at start. No journal<br>yet is not an error: journal_next then<br>returns 0.|a descriptor, or -1|



Details 1 asked you for two things that now pay off: every change of state goes through one function, and a job record can be written as one line of text. That one function now also appends the line. The line format is your own; two kinds of line are enough, and are only a suggestion: 

`SUBMIT T12-7 10 0 sort big.txt` (id, timeout, priority, command) and `STATE T12-7 DONE 0` . 

|/* at start, before listen() */<br>int r = journal_read_open("jobs.log");<br>char line[JOURNAL_LINE];<br>while (journal_next(r, line,<br>sizeof line) == 1)<br>apply(line);<br>journal_read_close(r);<br>requeue_running(); /* RUNNING -> QUEUED */<br>jfd = journal_open("jobs.log");|/* the one function that changes a state */<br>int set_state(const char *id, const char *st)<br>{<br>char line[JOURNAL_LINE];<br>snprintf(line, sizeof line,<br>"STATE %s %s", id, st);<br>if (journal_append(jfd, line) != 0)<br>return -1; /* no change */<br>apply(line);<br>return 0;<br>}|
|---|---|



TERM PROJECT, DETAILS 2 INHA UNIVERSITY IN TASHKENT | SOC 3010 OPERATING SYSTEMS 

- **apply never writes to the journal.** It only changes the table. At start you call apply alone, or the replay would write every line a second time. A line it does not understand is skipped. 

- **In a threaded server** , hold the job table's mutex while you write the journal line and apply it, so that the order of the lines in the file is the order of the changes. 

**`fsync`** **<mark>.</mark>** write <mark>gives the bytes to the OS, which keeps them in memory and writes them to the disk when it likes, often seconds later.</mark> `fsync(fd)` <mark>waits until the bytes are really on the disk;</mark> `journal_append` <mark>calls it for you after every line.</mark> `kill -9` <mark>ends the server, not the OS, so bytes already given to the OS still reach the disk. A power cut ends the OS too, and only fsync protects against that. Expect a question about it at the fair.</mark> 

## **4. Row 13** 

One row joins the twelve of Details 1 §5.4, written the same way: 

$C stands for `./client 127.0.0.1 5000` , and the first line of standard output and the exit code are compared. Run it yourselves before you upload. 

# Step 

Expected 

- 13Delete jobs.log; ./server 5000 &; ./worker 127.0.0.1 5000 1 &. A DONE 0 · B DONE 0 · C $←      ←     1 DONE 0; a ; c ; D differs from A, e           n B and C kill -TERM <worker pid>;whenbothhaveexited, ./server 5000 & and then ./worker 127.0.0.1 5000 1 &;12slater status ofA,BandC; fetch ofAandofC; $C submit "echo d" 10 →D 

A had finished, so it keeps its result and its output. B was `RUNNING` when the server died: it went back to `QUEUED` and ran again from the start on the new worker. 

C was `QUEUED` and simply waited. D shows that the ids continue. 

## **5. The report** 

One PDF named `report.pdf` in the root of the repository, **four pages at most** , written from what you built, not from what you hoped to build. Use these six headings, in this order: 

|**Heading**|**What it must show**|
|---|---|
|1. Design in one diagram|The three programs, the machines they run on, every<br>connection, where the job table and the journal live.|
|2. The protocol|Every message, one line each: its name, its fields, who sends<br>it, the answer. How the answer to`fetch`ends.|
|3. The policy and a trace that proves it|The policy you chose, in two sentences, and a trace from a<br>real run that shows it doing what you claim.|
|4. Part 2: the journal|Your line format; what the server does at restart, in order; one<br>command that must not run twice, and why.|
|5. One real failure|Something that went wrong, with your own log lines, how you<br>found the cause, and what you changed.|
|6. Who owns what|A table: every declared component and its owner. It must<br>agree with`README.md`.|



## **6. The fair** 

- **Online.** The fair runs from <mark>`Monday 21 to Friday 25 December 2026` ,</mark> live, in an online video call. One team per slot of <mark>10 minutes.</mark> 

- **Booking.** Book your slot from <mark>`Monday 14 to Friday 18 December` ,</mark> through the booking link on eClass (will be provided). One booking per team; a team that has not booked is given a slot. The timetable is published on <mark>`Saturday 19 December` ,</mark> and the link to the call comes with it. 

TERM PROJECT, DETAILS 2 INHA UNIVERSITY IN TASHKENT | SOC 3010 OPERATING SYSTEMS 

- **Be there, camera on.** Every member of the team is in the call, under their <u>own name, with the</u> CAMERA ON. A member who is not in the call with the camera on is counted **<u>as absent</u>** <u>, and an</u> absent member receives ZERO for the project. 

- **Two machines.** _The fair is online so that you can reach your hometowns before the holidays_ . For the same reason the rule of Details 1 §2 is relaxed. Either of these is accepted:  In both cases each machine shows its own address with `ip a` , and the worker is started with the server's address, not `127.0.0.1` . Server and worker inside the same machine still score zero for the whole project. Share the screen of every machine you use. 

   - Option 1. the original rule: two laptops, with your teammates in one room on the same network, the server on one and a worker on the other; or 

   - Option 2. (relaxed) one laptop with two virtual machines, the server in one and a worker in the other. 

- **The demo,** **<mark>one to two minutes.</mark>** Show two things: a job submitted, its status and its output across the two machines; then the server killed with `kill -9` in the middle of a job and started again, with nothing lost. The examiner may interrupt with a request, as Details 1 §6.2 says. 

- **The questions** fill the rest of the slot. They are asked at the code, on a shared screen, to the members the examiner chooses, on the components they own. The owner of durability and recovery shows the line that is written before the answer. 

- **<mark>Have ready</mark>** before your slot: the machines running and in the call, and the uploaded commit checked out and built ( `git log -1` shows it). 

**`ip a`** **<mark>.</mark>** <mark>Prints the network addresses of the machine. Ignore</mark> `lo` <mark>(that is</mark> `127.0.0.1` <mark>, the machine talking to itself); under the other interface, the line</mark> inet `192.168.1.23/24` <mark>gives the address, here</mark> `192.168.1.23` <mark>. The worker is then started as</mark> `./worker 192.168.1.23 5000` <mark>. How to make two machines see each other wil be shown in class.</mark> 

## **7. Dates** 

|**When**|**What**|
|---|---|
|`Friday 18 December 2026, 23:59`|**Upload**on eClass, one per team. No late upload.|
|`Monday 14 to Friday 18 December`|Booking of the fair slot, through the link on eClass.|
|`Saturday 19 December`|The timetable and the link to the call are published.|
|`Monday 21 to Friday 25 December 2026`|**The fair**, online, one slot of10 minutesper team.|



## **8. Upload checklist** 

1. One upload per team (one member may submit) on eClass by <mark>Friday 18 December 2026, 23:59:</mark> the repository URL (in the text area), a ZIP of the same commit, and `report.pdf` . This file will be considered as the last version of the submission. Later updates in github is not considered. 

2. make in the root builds server, worker and client on a fresh Ubuntu. `src/journal.h` is the given file, unchanged. 

3. `README.md` names the team number, the team leader and the owner of every declared component. 

4. Rows 1 to 13 pass on your own machine, with the commands exactly as written. 

5. `jobs.log` and `out/` are not in the repository (put them in . `gitignore` ). 

6. `report.pdf` is in the root, four pages or fewer, with the six headings of §5. 

7. Server and worker have run on two machines at least once before the fair. 

TERM PROJECT, DETAILS 2 INHA UNIVERSITY IN TASHKENT | SOC 3010 OPERATING SYSTEMS 

