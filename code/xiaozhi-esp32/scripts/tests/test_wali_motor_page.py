"""Execute the real embedded page script with a fake DOM and HTTP transport."""
from pathlib import Path
import json
import shutil
import subprocess
import unittest


class MotorPageTests(unittest.TestCase):
    def test_initial_zero_live_values_heartbeat_stop_and_disconnect(self):
        node = shutil.which("node")
        if not node:
            self.skipTest("Node.js unavailable")
        header = Path(__file__).resolve().parents[2] / "main/boards/wali-main-v1/wali_motor_web.h"
        script = header.read_text(encoding="utf-8").split("<script>", 1)[1].split("</script>", 1)[0]
        harness = r'''
const vm=require('node:vm'),assert=require('node:assert/strict');
const elements={},intervals=new Map(),events={},posts=[];
let fail=false,generation=1,gets=0,owner=0,holdNextSet=false,releaseSet;
const document={hidden:false,getElementById(id){return elements[id]??=( {value:id.startsWith('dir')?'1':'0',textContent:''} )},addEventListener(n,f){events[n]=f}};
const context=vm.createContext({document,window:{addEventListener(n,f){events[n]=f}},
 AbortSignal:{timeout(){return undefined}},setInterval(f,ms){intervals.set(ms,f)},
 fetch:async(url,options={})=>{if(fail)throw Error('offline');if(url.endsWith('/action')){
   const data=JSON.parse(options.body);posts.push(data);if(data.action==='stop'&&(data.force||owner===data.client_id)){++generation;owner=0;}
   if(data.action==='set'&&data.generation!==generation)return{ok:false,json:async()=>({error:'stale control'})};
   if(data.action==='set'&&owner&&owner!==data.client_id)return{ok:false,json:async()=>({error:'other controller'})};
   if(data.action==='set'&&(data.a||data.b))owner=data.client_id;
   const snapshot={ready:true,fault:false,inhibited:false,busy:!!(data.a||data.b),a:data.a||0,b:data.b||0,generation,owner};
   if(data.action==='set'&&holdNextSet){holdNextSet=false;await new Promise(resolve=>releaseSet=resolve)}
   return{ok:true,json:async()=>snapshot};
 }++gets;return{ok:true,json:async()=>({ready:true,fault:false,inhibited:false,busy:false,a:0,b:0,generation,owner})}}});
vm.runInContext(SOURCE,context);
const flush=()=>new Promise(resolve=>setImmediate(resolve));
const clientId=vm.runInContext('clientId',context);
(async()=>{
 await flush();assert.equal(posts.length,0);assert.equal(Number(elements.rangeA.value),0);assert.equal(Number(elements.rangeB.value),0);
 elements.rangeA.value=20;elements.rangeA.oninput();await flush();
 assert.deepEqual(posts.at(-1),{action:'set',a:20,b:0,generation:1,client_id:clientId});
 elements.numberB.value=35;elements.numberB.oninput();await flush();
 assert.equal(posts.at(-1).b,35);assert.equal(Number(elements.rangeB.value),35);
 elements.dirA.value=-1;elements.dirA.onchange();await flush();assert.equal(posts.at(-1).a,-20);
 let count=posts.length;await intervals.get(200)();await flush();assert.equal(posts.length,count+1);
 const beforeGets=gets;await intervals.get(600)();await flush();assert.equal(gets,beforeGets);
 elements.stop.onclick();await flush();assert.equal(posts.at(-1).action,'stop');
 count=posts.length;await intervals.get(200)();await flush();assert.equal(posts.length,count);
 assert.equal(Number(elements.rangeA.value),0);assert.equal(Number(elements.numberB.value),0);
 elements.rangeA.value=45;elements.rangeA.oninput();await flush();assert.equal(posts.at(-1).generation,2);
 // Expiry/another stop invalidates the generation and prevents an automatic restart.
 ++generation;await intervals.get(200)();await flush();await intervals.get(600)();await flush();
 count=posts.length;await intervals.get(200)();await flush();assert.equal(posts.length,count);
 assert.equal(Number(elements.rangeA.value),0);
 elements.rangeB.value=10;elements.rangeB.oninput();await flush();
 document.hidden=true;events.visibilitychange();await flush();assert.equal(posts.at(-1).action,'stop');
 document.hidden=false;elements.rangeA.value=25;elements.rangeA.oninput();await flush();
 fail=true;await intervals.get(200)();await flush();assert.equal(Number(elements.rangeA.value),0);
 count=posts.length;fail=false;await intervals.get(200)();await flush();assert.equal(posts.length,count);
 // A read-only page must not stop another controller when it hides or closes.
 owner=clientId+1;await vm.runInContext('refresh()',context);await flush();
 assert.equal(elements.rangeA.disabled,true);
 count=posts.length;events.pagehide();await flush();assert.equal(posts.length,count);
 document.hidden=true;events.visibilitychange();await flush();assert.equal(posts.length,count);
 document.hidden=false;elements.stop.onclick();await flush();assert.equal(posts.at(-1).force,true);
 assert.equal(owner,0);assert.equal(elements.rangeA.disabled,false);
 // A response initiated before Stop must not overwrite the newer stopped session.
 holdNextSet=true;elements.rangeA.value=20;elements.rangeA.oninput();await flush();
 elements.stop.onclick();await flush();const stoppedGeneration=vm.runInContext('generation',context);
 releaseSet();await flush();assert.equal(vm.runInContext('generation',context),stoppedGeneration);
 assert.equal(Number(elements.rangeA.value),0);
})().catch(e=>{console.error(e);process.exitCode=1});
'''.replace("SOURCE", json.dumps(script, ensure_ascii=True))
        result = subprocess.run([node], input=harness, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
