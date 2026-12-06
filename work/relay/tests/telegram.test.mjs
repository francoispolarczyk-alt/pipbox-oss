import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DatabaseSync } from 'node:sqlite';
import { readFileSync } from 'node:fs';
import worker from '../telegram-worker.js';
const clip = readFileSync(new URL('../test-fixtures/tone-1.ogg', import.meta.url));
class DB {
  constructor() {
    this.db = new DatabaseSync(':memory:');
    this.db.exec(readFileSync(new URL('../schema.sql',import.meta.url),'utf8'));
    this.db.exec(readFileSync(new URL('../migrations/0004_telegram_groups.sql',import.meta.url),'utf8'));
  }
  prepare(sql) {
    const stmt = this.db.prepare(sql);
    let args=[];
    const p={bind: (...a)=>{args=a;return p;}, first: async()=>stmt.get(...args)||null,
      all: async()=>({results:stmt.all(...args)}), run: async()=>stmt.run(...args)};
    return p;
  }
  async batch(statements) {
    this.db.exec('BEGIN');
    try { const results=[]; for(const s of statements) results.push(await s.run()); this.db.exec('COMMIT'); return results; }
    catch(e) { this.db.exec('ROLLBACK'); throw e; }
  }
}
function setup(t) {
  const data=new Map(), calls=[];
  const env={DB:new DB(), TELEGRAM_BOT_TOKEN:'test:token', TELEGRAM_BOT_USERNAME:'YOUR_BOT_USERNAME',
    TELEGRAM_WEBHOOK_SECRET:'webhook-secret', TELEGRAM_ADMIN_SECRET:'admin-secret', BOX_A_TOKEN:'box-a-token', BOX_B_TOKEN:'box-b-token',
    AUDIO:{put:async(k,v)=>data.set(k,v),delete:async k=>data.delete(k),get:async k=>data.get(k)||null}};
  let botAdmin=true, failPut=false;
  env.AUDIO.put=async(k,v)=>{if(failPut)throw Error('quota'); data.set(k,v);};
  t.mock.method(globalThis,'fetch',async(url,init)=>{
    const method=String(url).split('/').pop();
    if(String(url).includes('/file/bot')) return new Response(clip,{headers:{'content-length':String(clip.length)}});
    const payload=init.body instanceof FormData ? init.body : JSON.parse(init.body);
    calls.push({method,payload});
    if(method==='getFile') return Response.json({ok:true,result:{file_path:'voice.ogg'}});
    if(method==='getMe') return Response.json({ok:true,result:{id:900}});
    if(method==='getChatMember') return Response.json({ok:true,result:{status:payload.user_id===900&&!botAdmin?'member':'administrator'}});
    if(method==='sendVoice') { assert.deepEqual(Buffer.from(await payload.get('voice').arrayBuffer()),clip); return Response.json({ok:true,result:{message_id:10}}); }
    if(method==='sendMessage')return Response.json({ok:true,result:{message_id:11}});
    throw Error('Unexpected network call '+method); // No codec/paid-host call allowed.
  });
  const req=(path,options={})=>worker.fetch(new Request('https://test.invalid'+path,options),env);
  const box=(path,options={})=>req(path,{...options,headers:{authorization:'Bearer box-a-token','x-destination':'telegram',...options.headers}});
  let update=1;
  const message=(chat,id=42)=>({chat:{id:chat,type:chat<0?'supergroup':'private',title:'Family'},from:{id,is_bot:false},date:1700000000});
  const hook=(msg,id=update++)=>req('/telegram/webhook',{method:'POST',headers:{'x-telegram-bot-api-secret-token':'webhook-secret'},body:JSON.stringify({update_id:id,message:msg})});
  const upload=id=>box('/v1/messages',{method:'POST',headers:{'content-type':'audio/ogg','x-message-id':id.repeat(32)},body:clip});
  const seed=()=>env.DB.db.exec("INSERT INTO telegram_chats VALUES ('42','box-a','Owner','owner',1)");
  return {env,data,calls,req,box,hook,message,upload,seed,setAdmin:v=>botAdmin=v,setFail:v=>failPut=v};
}
test('private voice notes: queue, unchanged Opus, one-at-a-time deletion, retry and outgoing deduplication',async t=>{
  const a=setup(t);a.seed();
  assert.equal((await a.box('/v1/health')).status,200); // No CODEC_URL exists.
  for(const id of [10,11]) assert.equal((await a.hook({...a.message(42),voice:{file_id:'voice',duration:1}},id)).status,200);
  assert.equal(a.data.size,2);
  await a.hook({...a.message(42),voice:{file_id:'voice',duration:1}},10);
  assert.equal(a.data.size,2);
  const list=(await (await a.box('/v1/inbox')).json()).messages;
  assert.equal(list.length,2); assert(list[0].created_at<list[1].created_at);
  const audio=await a.box(`/v1/messages/${list[0].id}/audio`);
  assert.equal(audio.headers.get('content-type'),'audio/ogg');assert.deepEqual(Buffer.from(await audio.arrayBuffer()),clip);
  assert.equal((await a.box(`/v1/messages/${list[0].id}/played`,{method:'POST'})).status,200);
  assert.equal(a.data.size,1);assert.equal((await (await a.box('/v1/inbox')).json()).messages.length,1);
  assert.equal((await a.box(`/v1/messages/${list[0].id}/played`,{method:'POST'})).status,200);
  assert.equal((await a.upload('a')).status,201);assert.equal((await a.upload('a')).status,200);
  const sent=a.calls.filter(x=>x.method==='sendVoice');assert.equal(sent.length,1);assert.equal(sent[0].payload.get('chat_id'),'42');
});
test('authentication, unpaired sender, limits and malformed audio',async t=>{
  const a=setup(t);a.seed();
  assert.equal((await a.req('/v1/inbox')).status,401);
  assert.equal((await a.req('/telegram/webhook',{method:'POST',body:'{}'})).status,401);
  await a.hook({...a.message(99,99),voice:{file_id:'voice',duration:1}});assert.equal(a.data.size,0);
  await a.hook({...a.message(42),voice:{file_id:'voice',duration:31}});assert.equal(a.data.size,0);
  assert.equal((await a.box('/v1/messages',{method:'POST',headers:{'content-type':'audio/ogg','x-message-id':'c'.repeat(32)},body:'not audio'})).status,400);
  assert.equal((await a.box('/v1/messages',{method:'POST',headers:{'content-type':'audio/ogg','x-message-id':'c'.repeat(32),'content-length':'2000001'},body:clip})).status,413);
});
test('pending KV failure recovers on webhook retry without losing or duplicating note',async t=>{
  const a=setup(t);a.seed();const msg={...a.message(42),voice:{file_id:'voice',duration:1}};
  a.setFail(true);assert.equal((await a.hook(msg,51)).status,500);
  assert.equal((await (await a.box('/v1/inbox')).json()).messages.length,0);
  a.setFail(false);assert.equal((await a.hook(msg,51)).status,200);
  assert.equal((await (await a.box('/v1/inbox')).json()).messages.length,1);
});
test('owner-authorized groups work both ways and private mode disconnects group',async t=>{
  const a=setup(t);a.seed();
  await a.hook({...a.message(42),text:'/group'});
  const command=a.calls.at(-1).payload.text.match(/\/pair@\S+ [a-f0-9]{36}/)[0];
  await a.hook({...a.message(-100,99),text:command});
  assert.equal(a.env.DB.db.prepare('SELECT * FROM telegram_routes').all().length,0);
  a.setAdmin(false);await a.hook({...a.message(-100),text:command});
  assert.equal(a.env.DB.db.prepare('SELECT * FROM telegram_routes').all().length,0);
  a.setAdmin(true);assert.equal((await a.hook({...a.message(-100),text:command})).status,200);
  assert.equal(a.env.DB.db.prepare('SELECT chat_id FROM telegram_routes').get().chat_id,'-100');
  assert.equal((await a.upload('b')).status,201);assert.equal(a.calls.filter(x=>x.method==='sendVoice').at(-1).payload.get('chat_id'),'-100');
  await a.hook({...a.message(-100,77),voice:{file_id:'voice',duration:1}});assert.equal(a.data.size,1);
  await a.hook({...a.message(-200,77),voice:{file_id:'voice',duration:1}});assert.equal(a.data.size,1);
  await a.hook({...a.message(-100,900),from:{id:900,is_bot:true},voice:{file_id:'voice',duration:1}});assert.equal(a.data.size,1);
  await a.hook({...a.message(42),text:'/useprivate'});
  await a.hook({...a.message(-100),text:command}); // Replay must not re-enable group.
  assert.equal(a.env.DB.db.prepare('SELECT chat_id FROM telegram_routes').get().chat_id,'42');
  await a.hook({...a.message(-100,77),voice:{file_id:'voice',duration:1}});assert.equal(a.data.size,1);
  assert.equal((await a.upload('c')).status,201);assert.equal(a.calls.filter(x=>x.method==='sendVoice').at(-1).payload.get('chat_id'),'42');
});

test('firmware text inbox stays queued through download and empties only after individual played receipts',async t=>{
  const a=setup(t);a.seed();
  for(const update of [101,102,103])
    assert.equal((await a.hook({...a.message(42),voice:{file_id:'voice',duration:1}},update)).status,200);
  const list=(await (await a.box('/v1/inbox')).json()).messages;
  assert.equal(list.length,3);
  const getLines=async()=> (await (await a.box('/v1/inbox-lines')).text());
  const firstLines=await a.box('/v1/inbox-lines');
  assert.equal(firstLines.headers.get('x-pipbox-ready'),'true');
  assert.equal(await firstLines.text(),list.map(m=>`${m.created_at} ${m.id}\n`).join(''));
  assert.equal(await getLines(),list.map(m=>`${m.created_at} ${m.id}\n`).join(''));
  for(let index=0;index<list.length;++index) {
    const expected=list.slice(index).map(m=>`${m.created_at} ${m.id}\n`).join('');
    assert.equal(await getLines(),expected);
    for(const line of expected.trim().split('\n')) assert.match(line,/^\d{13} [a-f0-9]{32}$/);
    const id=list[index].id;
    const response=await a.box(`/v1/messages/${id}/audio`);
    assert.equal(response.status,200);
    assert.equal(Number(response.headers.get('content-length')),clip.length);
    assert.deepEqual(Buffer.from(await response.arrayBuffer()),clip);
    assert.equal(await getLines(),expected,'downloading must never acknowledge playback');
    assert.equal((await a.box(`/v1/messages/${id}/played`,{method:'POST'})).status,200);
    assert.equal((await a.box(`/v1/messages/${id}/played`,{method:'POST'})).status,200);
  }
  assert.equal(await getLines(),'');
  assert.equal(a.data.size,0);
});

test('inbox-lines reports telegram readiness so health is not a second poll',async t=>{
  const a=setup(t);
  assert.equal((await a.box('/v1/health')).status,503);
  const unready=await a.box('/v1/inbox-lines');
  assert.equal(unready.status,503);
  assert.equal((await unready.json()).ready,false);
  a.seed();
  const ready=await a.box('/v1/inbox-lines');
  assert.equal(ready.status,200);
  assert.equal(ready.headers.get('x-pipbox-ready'),'true');
  assert.equal(await ready.text(),'');
  assert.equal((await a.box('/v1/health')).status,200);
  a.env.TELEGRAM_BOT_TOKEN='';
  assert.equal((await a.box('/v1/inbox-lines')).status,503);
  assert.equal((await a.box('/v1/health')).status,503);
});
