import socket,subprocess,time,os
srv=socket.socket(); srv.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); srv.bind(('127.0.0.1',5056)); srv.listen(1)
w=subprocess.Popen(['./worker','127.0.0.1','5056','1'])
c,_=srv.accept(); f=c.makefile('rwb',buffering=0); f.readline()
def fds(p): return len(os.listdir(f'/proc/{p}/fd'))
def rep():
    h=f.readline().decode().split(); f.read(int(h[-1])); return h
base=fds(w.pid)
c.sendall(b'JOB a 1 0 sh -c "sleep 100"\n'); print(rep())
time.sleep(0.3); print('sleep procs:',subprocess.run('ps -eo pid,ppid,stat,comm | grep -w sleep | grep -v grep',shell=True,capture_output=True).stdout.decode())
for i in range(100):
    c.sendall(f'JOB j{i} 5 0 echo hi\n'.encode()); rep()
print('fds before/after 100 jobs:',base,fds(w.pid))
print('children of worker:',subprocess.run(['pgrep','-P',str(w.pid)],capture_output=True).stdout.split())
w.terminate(); w.wait(); print('exit',w.returncode)
