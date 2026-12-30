# A made-up engine and player for the server to talk to
import asyncio,json,sys,os
D=sys.argv[1]; st={"mics":[{"alive":True,"silent":True,"level":.0,"gaps":0,"voice":False,"auto":2},{"alive":True,"silent":False,"level":.02,"gaps":0,"voice":True,"auto":3}],"on":False,"mic1":50,"mic2":50,"reverb":30,"volume":60,"song":30,"gain":3840,"level":0,"songLevel":0,"output":True,"dropouts":0,"notches":0,"resets":0,"test":""}
async def eng(r,w):
    while l:=await r.readline():
        a=l.decode().split(); open(D+"/eng.log","a").write(l.decode())
        if a[0] in st and len(a)>1: st[a[0]]=bool(float(a[1])) if a[0]=="on" else float(a[1])
        st["mics"][0]["silent"]=not os.path.exists(D+"/wake")
        w.write((json.dumps(st)+"\n").encode()); await w.drain()
import time
P={"t":None}
def val(c):
    on=P["t"] is not None and time.time()-P["t"]<P.get("len",4)
    if c[0]=="loadfile": P["t"]=time.time() if "http" in str(c[1]) else None; P["len"]=60 if "long" in str(c[1]) else 4
    if c[0]=="stop": P["t"]=None
    if c[0]=="get_property": return {"time-pos":time.time()-P["t"] if on else None,"idle-active":not on,"duration":60,"pause":False}.get(c[1])
async def mpv(r,w):
    while l:=await r.readline():
        open(D+"/mpv.log","a").write(l.decode()); m=json.loads(l); c=m["command"]
        w.write((json.dumps({"error":"success","request_id":m.get("request_id",0),"data":val(c)})+"\n").encode())
        if c[0]=="loadfile" and "http" in str(c[1]):
            for e in ("start-file","file-loaded","playback-restart"): w.write((json.dumps({"event":e})+"\n").encode())
        await w.drain()
async def main():
    await asyncio.start_unix_server(eng,D+"/engine.sock"); await asyncio.start_unix_server(mpv,D+"/mpv.sock"); await asyncio.Event().wait()
asyncio.run(main())
