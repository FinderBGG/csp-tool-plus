'use strict';
const net=require('node:net');
const MAGIC=0x31534856,PIPE='\\\\.\\pipe\\CSP_VHSV_PaintPalette_v1';
function hsv(rgb){
 const [r,g,b]=rgb.map(x=>x/255),v=Math.max(r,g,b),lo=Math.min(r,g,b),d=v-lo;
 let h=0;if(d)h=v===r?((g-b)/d)%6:v===g?(b-r)/d+2:(r-g)/d+4;
 return {h:(h*60+360)%360,s:v?d/v*100:0,v:v*100};
}
function snapshot(reply){
 const rgb=reply.rgb.map(x=>Math.round(x/0xffffffff*255));
 const ordinary=hsv(rgb);if(!ordinary.s)ordinary.h=reply.h*360;
 return {schemaVersion:2,rgb:{r:rgb[0],g:rgb[1],b:rgb[2]},formats:{hsv:ordinary,
  vhsv:{h:reply.h*360,s:reply.s*100,v:reply.v*100}},nativeMode:'vhsv',colorIndex:reply.target};
}
function coordinates(color){
 if(!color||!Object.hasOwn(color,'hsv_s_vhsv'))return null;
 const c=[color.hsv_h/360,color.hsv_s_vhsv/100,color.hsv_v/100];
 return c.every(x=>Number.isFinite(x)&&x>=0&&x<=1)?c:null;
}
function canonicalFallback(color){
 if(!coordinates(color))return color;
 const c=hsv([color.r,color.g,color.b]);return {...color,hsv_h:c.h,hsv_s:c.s,hsv_v:c.v};
}
class CspVhsvBridge {
 constructor({allowed=()=>false,publish=()=>{},log=()=>{},path=PIPE,pollMs=16}={}){
  Object.assign(this,{allowed,publish,log,path});this.socket=null;this.pending=null;this.buffer=Buffer.alloc(0);
  this.cache=null;this.seq=0;this.chain=Promise.resolve();this.connecting=null;this.retryAt=0;
  this.latest=null;this.draining=false;this.polling=false;this.closed=false;this.lastPublished='';this.writes=0;
  this.ownsV=false;this.intent=0;this.optimistic=null;this.roundTrips=0;this.maxRoundTripMs=0;
  this.timer=pollMs?setInterval(()=>this.poll(),pollMs):null;this.timer?.unref();
  this.log('compatibility module 26w42d ready');
 }
 // A delayed response is not a native H-mode transition. The old 300 ms cache
 // expiry let ordinary RGB/HSV events overwrite clipped V-HSV coordinates.
 active(){return !this.closed&&this.allowed()&&!!this.socket&&!this.socket.destroyed&&this.ownsV;}
 current(){return this.active()?(this.optimistic||(this.cache?snapshot(this.cache):null)):null;}
 close(){this.closed=true;clearInterval(this.timer);this.drop(new Error('bridge closed'));}
 drop(error){
  this.cache=null;this.ownsV=false;this.optimistic=null;this.lastPublished='';this.buffer=Buffer.alloc(0);this.socket?.destroy();this.socket=null;
  this.opening?.destroy();this.opening=null;
  const pending=this.pending;this.pending=null;if(pending){clearTimeout(pending.timer);pending.reject(error);}
 }
 async connect(){
  if(this.closed)throw Error('bridge closed');if(this.socket&&!this.socket.destroyed)return;
  if(Date.now()<this.retryAt)throw Error('bridge unavailable');
  if(this.connecting)return this.connecting;
  this.connecting=new Promise((resolve,reject)=>{
   const socket=net.createConnection(this.path);this.opening=socket;let established=false;
   const timer=setTimeout(()=>socket.destroy(new Error('bridge connect timeout')),300);
   socket.once('connect',()=>{clearTimeout(timer);this.opening=null;if(this.closed){socket.destroy();reject(Error('bridge closed'));return;}established=true;this.socket=socket;this.log('local V-HSV channel connected');resolve();});
   socket.on('data',bytes=>{
    if(this.socket!==socket)return;
    this.buffer=Buffer.concat([this.buffer,bytes]);
    if(this.buffer.length>64||!this.pending){this.drop(Error('unexpected bridge frame'));return;}
    if(this.buffer.length!==64)return;
    const b=this.buffer;this.buffer=Buffer.alloc(0);const p=this.pending;this.pending=null;clearTimeout(p.timer);
    if(b.readUInt32LE(0)!==MAGIC||b.readUInt32LE(4)!==1||b.readUInt32LE(12)!==p.seq||b.readUInt32LE(60)!==0){p.reject(Error('bridge identity mismatch'));this.drop(Error('invalid frame'));return;}
    const reply={status:b.readUInt32LE(8),epoch:b.readUInt32LE(16),target:b.readUInt32LE(20),mode:b.readUInt32LE(24),revision:b.readUInt32LE(28),
     h:b.readFloatLE(32),s:b.readFloatLE(36),v:b.readFloatLE(40),rgb:[44,48,52].map(x=>b.readUInt32LE(x)),pid:b.readUInt32LE(56),at:Date.now()};
    if(reply.status===0&&(!reply.epoch||reply.target>1||reply.mode!==1||![reply.h,reply.s,reply.v].every(x=>Number.isFinite(x)&&x>=0&&x<=1))){p.reject(Error('invalid bridge color'));this.drop(Error('invalid color'));return;}
    ++this.roundTrips;this.maxRoundTripMs=Math.max(this.maxRoundTripMs,Date.now()-p.started);
    p.resolve(reply);
   });
   socket.on('error',error=>{clearTimeout(timer);this.retryAt=Date.now()+1000;if(!established)reject(error);else if(this.socket===socket)this.drop(error);});
   socket.on('close',()=>{clearTimeout(timer);if(!established)reject(Error('bridge closed before connection'));if(this.socket===socket)this.drop(Error('bridge disconnected'));});
  }).finally(()=>{this.connecting=null;});return this.connecting;
 }
 rpc(operation,c=null,seed=null,guard=null){
  const task=async()=>{
   await this.connect();if(guard&&!guard())return null;
   const seq=++this.seq>>>0,b=Buffer.alloc(40);
   [MAGIC,1,operation,seq,seed?.epoch||0,seed?.target||0].forEach((x,i)=>b.writeUInt32LE(x,i*4));
   if(c)c.forEach((x,i)=>b.writeFloatLE(x,24+i*4));
   return new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>this.drop(Error('bridge response timeout')),2000);
    this.pending={seq,resolve,reject,timer,started:Date.now()};this.socket.write(b);
   });
  };
  const result=this.chain.then(task);this.chain=result.catch(()=>{});return result;
 }
 accept(reply,publish=true){
  if(reply.status===0){this.cache=reply;this.ownsV=true;}
  else if(reply.status===2||!reply.mode){this.cache=null;this.ownsV=false;}
  else if(this.cache&&(this.cache.epoch!==reply.epoch||this.cache.target!==reply.target))this.cache=null;
  if(reply.status!==0||!publish||!this.active())return;
  const key=[reply.pid,reply.epoch,reply.target,reply.revision].join(':');
  if(key!==this.lastPublished){this.lastPublished=key;this.publish(snapshot(reply));}
 }
 async poll(){
  if(this.polling||this.draining||!this.allowed()||this.closed)return;
  this.polling=true;const intent=this.intent;
  try{this.accept(await this.rpc(1),intent===this.intent&&!this.draining);}catch{this.cache=null;}finally{this.polling=false;}
 }
 select(color){
  const c=coordinates(color);if(!c||!this.allowed()||this.closed)return Promise.resolve({handled:false});
  return new Promise(resolve=>{
   // Superseded drags must never fall through and overwrite the latest color.
   if(this.latest)this.latest.resolve({handled:true,result:{ok:true,superseded:true}});
   const rgb=[color.r,color.g,color.b];
   this.optimistic=this.active()&&rgb.every(x=>Number.isFinite(x)&&x>=0&&x<=255)?
    snapshot({h:c[0],s:c[1],v:c[2],rgb:rgb.map(x=>Math.round(x/255*0xffffffff)),target:this.cache?.target??0}):null;
   this.latest={c,resolve,intent:++this.intent};if(!this.draining)this.drain();
  });
 }
 async drain(){
  this.draining=true;
  while(this.latest){
   const item=this.latest;this.latest=null;let sent=false;const knownV=this.active();
   const superseded=()=>item.intent!==this.intent;
   const resolveSuperseded=()=>item.resolve({handled:true,result:{ok:true,superseded:true}});
   try{
    if(!this.allowed()||this.closed){item.resolve({handled:true,result:{ok:false,error:'CSP target changed'}});continue;}
    // The server validates epoch and target on every write; an established
    // session needs no extra read round trip for every pointer sample.
    let seed=this.active()?this.cache:null;
    if(!seed){seed=await this.rpc(1);this.accept(seed,false);}
    if(superseded()){resolveSuperseded();continue;}
    if(seed.status===2||!seed.mode){item.resolve({handled:false});continue;}
    if(seed.status!==0){item.resolve({handled:true,result:{ok:false,error:'CSP color dialog is busy'}});continue;}
    // Recheck after asynchronous negotiation, before a write can be queued.
    if(!this.allowed()){item.resolve({handled:true,result:{ok:false,error:'CSP target changed'}});continue;}
    const result=await this.rpc(2,item.c,seed,()=>{
     if(superseded()||!this.allowed()||this.closed)return false;
     sent=true;return true;
    });
    if(!result){item.resolve({handled:true,result:{ok:superseded(),superseded:superseded()}});continue;}
    const latest=!superseded();if(latest)this.optimistic=null;
    this.accept(result,latest);
    if(++this.writes===1||this.writes%64===0||result.status!==0)this.log('selection status='+result.status+' sequence='+this.seq+' roundTrips='+this.roundTrips+' maxRoundTripMs='+this.maxRoundTripMs);
    if(result.status===2){if(latest)item.resolve({handled:false});else resolveSuperseded();continue;}
    item.resolve({handled:true,result:{ok:result.status===0,vhsv:true,status:result.status}});
   }catch(error){
    this.cache=null;
    // After a write was sent its outcome may be unknown; never send a second
    // write through the original connection and silently discard its coordinates.
    if(superseded())resolveSuperseded();
    else item.resolve(sent||knownV?{handled:true,result:{ok:false,error:error.message}}:{handled:false});
   }
  }
  this.draining=false;this.optimistic=null;
 }
 canonicalFallback(color){return canonicalFallback(color);}
}
module.exports={CspVhsvBridge,coordinates,canonicalFallback,snapshot,hsv,MAGIC,PIPE};
