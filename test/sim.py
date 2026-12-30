"""Runs the Pi's server for real against a made-up player, sound engine and song service: no Pi, no sound, no internet.
uv run --with aiohttp --with pillow --with qrcode test/sim.py [seconds to stay up at http://127.0.0.1:8199/#simkey]"""
import tempfile,asyncio,json,os,sys,subprocess,shutil,time,re
import aiohttp
D=os.path.dirname(os.path.abspath(__file__)); W=os.path.dirname(D); R=tempfile.mkdtemp(prefix="ksim"); os.makedirs(R+"/state"); os.makedirs(R+"/srv")
FONT=subprocess.run(["fc-match","-f","%{file}","Inter"],capture_output=True,text=True).stdout
for f in os.listdir(W+"/pi/server"):
    if f.endswith((".py",".html")):
        s=open(f"{W}/pi/server/{f}").read()
        s=re.sub(r'F\.truetype\(f"/usr[^)]*\)',f'F.truetype("{FONT}", size)',s).replace('"/sys/class/drm"',f'"{R}/drm"').replace('"/proc"',f'"{R}/proc"'); open(f"{R}/srv/{f}","w").write(s)
os.makedirs(R+"/drm/card0-HDMI-A-1"); LINK=R+"/drm/card0-HDMI-A-1/status"; open(LINK,"w").write("connected\n")
open(R+"/state/key","w").write("simkey"); open(R+"/state/hostkey","w").write("hk")
env={**os.environ,"STATE_DIRECTORY":R+"/state","RUNTIME_DIRECTORY":R,"ENGINE":R+"/engine.sock","PORT":"8199"}
V=sys.executable; log=open(R+"/server.log","w")
def start(): p=subprocess.Popen([V,R+"/srv/server.py"],env=env,stdout=log,stderr=log); PS.append(p); return p
bad=0; PS=[]
def ok(n,c,x=""):
    global bad; bad+=not c; print("ok  " if c else "FAIL",n,x)
async def main():
    fk=subprocess.Popen([V,D+"/sim_fake.py",R]); PS.append(fk); await asyncio.sleep(1); sv=start(); await asyncio.sleep(2)
    B="http://127.0.0.1:8199"; H={"X-Key":"simkey"}
    async with aiohttp.ClientSession() as c:
        async def st():
            async with c.get(B+"/api/state",headers=H) as r: return await r.json()
        async def post(p,j=None):
            async with c.post(B+"/api/"+p,headers=H,json=j) as r: return r.status,(await r.json() if r.status==200 else await r.text())
        async with c.get(B+"/api/state") as r: ok("no key is refused",r.status==403)
        host_ws=None; fail=set()
        async def host():
            nonlocal host_ws
            async with c.ws_connect(B+"/host") as ws:
                host_ws=ws; await ws.send_json({"key":"hk"})
                async for m in ws:
                    q=json.loads(m.data)
                    if q["do"]=="find": await ws.send_json({"id":q["id"],"out":[{"video":f"vid{i:08d}","title":f"Song {i}","by":"x","time":"3:00"} for i in range(4)]})
                    elif q["video"] in fail: await ws.send_json({"id":q["id"],"error":"YouTube won’t play this one"})
                    else: await ws.send_json({"id":q["id"],"out":["https://a.googlevideo.com/long"+q["video"] if q["video"][-1]=="2" else "https://a.googlevideo.com/"+q["video"]]})
        a=await st(); ok("songs offline is known",not a["songs"]["host"])
        loads=lambda: open(R+"/mpv.log").read().count("loadfile")
        await asyncio.sleep(3); open(LINK,"w").write("disconnected\n"); await asyncio.sleep(4); n0=loads(); await asyncio.sleep(12); ok("soundbar off: nothing is sent to the player",loads()==n0,loads()-n0)
        open(LINK,"w").write("connected\n"); await asyncio.sleep(4); ok("soundbar back: the picture returns",loads()>n0)
        z=subprocess.Popen(["sleep","99"]); PS.append(z); os.makedirs(f"{R}/proc/{z.pid}"); open(f"{R}/proc/{z.pid}/comm","w").write("mpv\n")
        os.rename(R+"/mpv.sock",R+"/m"); await asyncio.sleep(16); ok("a player that stops answering is ended",z.poll()==-9); os.rename(R+"/m",R+"/mpv.sock"); n0=loads(); await asyncio.sleep(5); ok("then the picture returns",loads()>n0)
        ht=asyncio.create_task(host()); await asyncio.sleep(1); a=await st(); ok("host connects",a["songs"]["host"])
        r=await (await c.get(B+"/api/find?q=abc",headers=H)).json(); ok("search",len(r["results"])==4)
        fail.add("vid00000000")
        for i in (0,1,2,3): 
            r=await post("add",{"video":f"vid{i:08d}","title":f"Song {i}","by":"x","time":"3:00"}); 
            if r[0]!=200: print(r)
        await asyncio.sleep(3); a=await st(); ok("failing song skipped, reason shown",a["songs"]["now"] and a["songs"]["now"]["title"]=="Song 1" and "Skipped Song 0" in a["songs"]["note"],a["songs"]["note"])
        await post("set?on=1"); await asyncio.sleep(1.5); ok("tap hint over the video","Tap the top of Mic 1" in open(R+"/mpv.log").read())
        await asyncio.sleep(3); a=await st(); ok("next song plays",a["songs"]["now"] and a["songs"]["now"]["title"]=="Song 2",a["songs"]["phase"])
        ok("engine told of each new song",open(R+"/eng.log").read().count("newsong")>=2)
        await post("add",{"video":"vid00000001","title":"Song 1b"}); q=(await st())["songs"]["queue"]; await post(f"first?id={q[-1]['id']}"); q=(await st())["songs"]["queue"]; ok("play next",q[0]["title"]=="Song 1b",[x["title"] for x in q])
        sv.kill(); sv.wait(); sv=start(); await asyncio.sleep(3); ht.cancel(); ht=asyncio.create_task(host()); await asyncio.sleep(1.5)
        a=await st(); q=a["songs"]["queue"]; ok("after a hard kill the queue is back and waits",a["songs"]["resting"] and a["songs"]["phase"]=="idle" and [x["title"] for x in q]==["Song 2","Song 1b","Song 3"],[x["title"] for x in q])
        await post("control?do=carry-on"); await asyncio.sleep(2); a=await st(); ok("carry on plays",a["songs"]["phase"]=="playing" and not a["songs"]["resting"])
        await post("set?song=77"); await post("set?mic1=20"); await post("reset"); a=await st(); ok("reset sound",(a["song"],a["mic1"],a["volume"])==(30,50,60)); ok("reset is saved",json.load(open(R+"/state/settings.json"))["song"]==30)
        for x in (await st())["songs"]["queue"]: await post(f"remove?id={x['id']}")
        await post("control?do=skip"); await asyncio.sleep(1.5); a=await st(); ok("empty and idle",a["songs"]["phase"]=="idle" and not a["songs"]["queue"]); ok("empty queue saved",json.load(open(R+"/state/queue.json"))==[])
        open(R+"/state/queue.json","w").write("{broken"); sv.terminate(); sv.wait(); sv=start(); await asyncio.sleep(2); ok("a damaged queue file does no harm",(await st())["songs"]["queue"]==[])
        n0=open(R+"/eng.log").read().count("newsong"); ht.cancel(); ht=asyncio.create_task(host()); await asyncio.sleep(1)
        await post("add",{"video":"vid00000002","title":"Y2"}); await post("add",{"video":"vid00000003","title":"Y3"}); await asyncio.sleep(2.5); a=await st(); ok("a new song is levelled",open(R+"/eng.log").read().count("newsong")>n0)
        if len(sys.argv)>1: print("serving"); await asyncio.sleep(int(sys.argv[1]))
        ht.cancel()
    sv.terminate(); fk.terminate(); print("failures",bad); return bad
try: bad=asyncio.run(main())
finally:
    for p in PS: p.kill()
    print(open(R+"/server.log").read()[-1500:])
sys.exit(bool(bad))
