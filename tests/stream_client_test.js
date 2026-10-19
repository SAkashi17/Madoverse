// A DOM/fetch mock checks the asynchronous generation guard without launching
// a browser. Fullscreen, native decode, and physical display remain unverified.
'use strict';
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const events = {}, requests = [], decodes = [], draws = [];
let closed = 0;
const elements = {};
for (const id of ['image','state','tracking','tracking-reset','calibration','surface','start','stop','mouse','timing','rectangle']) {
  elements['#'+id] = {style:{}, checked:false, classList:{toggle(){}}, addEventListener(name, callback) { this[name] = callback; }};
}
elements['#image'].getContext = () => ({drawImage(bitmap) { draws.push(bitmap); }});
elements['#image'].getBoundingClientRect = () => ({left:0,top:0,width:800,height:400});
const decode = () => new Promise(resolve => decodes.push(resolve));
let statusPayload = {mode:'camera', tracking_state:'waiting', camera:{last_observation:{accepted:false, rejection_reason:'reprojection_error'}}};
let resetRequests = 0;
const context = {console, URL, URLSearchParams, AbortController, setTimeout,clearTimeout,
  innerWidth:1000, innerHeight:600,devicePixelRatio:2,performance,
  location:{pathname:'/view/A'},window:{createImageBitmap:decode},createImageBitmap:decode,
  addEventListener:(event,callback)=>{events[event]=callback;},
  document:{querySelector: selector => elements[selector],fullscreenElement:true},
  fetch:async (url,options={}) => {
    if (url === '/api/v1/status') return {ok:true,json:async()=>statusPayload};
    if (url === '/api/v1/tracking/reset') {
      assert.equal(options.method,'POST');resetRequests++;return {ok:true};
    }
    if (url.startsWith('/api/v1/viewport/')) return {};
    assert.ok(url.startsWith('/api/v1/frame/'));
    return new Promise((resolve,reject)=>{
      const entry={url,resolve,reject,settled:false}; requests.push(entry);
      options.signal.addEventListener('abort',()=>{ entry.settled=true; reject(new Error('aborted')); },{once:true});
      const pending=requests.filter(request=>!request.settled);
      assert.ok(pending.length<=1,'more than one frame request was in flight');
    });
  }
};
const tick = () => new Promise(resolve=>setImmediate(resolve));
function respond(request, id) {
  request.settled=true;
  request.resolve({ok:true,status:200,blob:async()=>({}),headers:{get:key=>({'X-Frame-Epoch':'boot-1','X-Frame-Id':id,
    'X-Render-Started-Ns':'12345678901234567890','X-Eye-Sequence':'9007199254740995'})[key]}});
}
function bitmap() {return {width:400,height:200,close(){closed++;}};}
async function test() {
  vm.runInNewContext(fs.readFileSync(path.join(__dirname,'../web/client.js'),'utf8'),context);
  await elements['#start'].click();
  await tick();
  assert.ok(elements['#tracking'].textContent.includes('ずれが大きい'),'waiting reprojection rejection is invisible');
  assert.equal(elements['#tracking-reset'].hidden,false);
  await elements['#tracking-reset'].click();
  assert.equal(resetRequests,1);assert.equal(elements['#tracking-reset'].disabled,false);
  assert.equal(requests.length,1);
  respond(requests[0],'9007199254740992'); await tick();
  assert.equal(decodes.length,1);
  events.resize();
  // A rapid stop/start while decode is pending must reuse the same pipeline.
  elements['#stop'].click(); await elements['#start'].click();
  assert.equal(requests.length,1,'rapid restart launched a second pipeline');
  assert.equal(decodes.length,1,'rapid restart launched a second decode');
  decodes.shift()(bitmap()); await tick();
  assert.equal(draws.length,0,'a decode from before resize reached the new canvas');
  assert.equal(closed,1,'stale ImageBitmap was not closed');
  assert.equal(requests.length,2);
  respond(requests[1],'9007199254740993'); await tick(); decodes.shift()(bitmap()); await tick();
  assert.equal(draws.length,1);
  assert.equal(closed,2);
  assert.ok(elements['#state'].textContent.includes('render ns 12345678901234567890 · eye 9007199254740995'),
    'timing/eye metadata lost string precision in visible overlay');
  assert.equal(new URL('http://localhost'+requests[2].url).searchParams.get('after'),'9007199254740993','64-bit frame ID lost precision');
  elements['#stop'].click(); await tick(); events.pagehide();
  assert.equal(requests.length,3);
  console.log('PASS JS mocked tracking rejection/reset, delayed decode/resize, one frame request, resource release, 64-bit frame ID');
}
test().catch(error=>{console.error(error);process.exitCode=1;});
