// Exercise LuCI view methods in Node with no browser or network.
const assert=require('node:assert/strict'),fs=require('fs');
const viewCode=fs.readFileSync(__dirname+'/../../openwrt/files/package/kernel/ac86u-dualboot/src/view.js','utf8');
function E(tag,attr={},children=[]) {
    return {tag,attr,children,isConnected:true,
        appendChild(x){this.children.push(x);}, get firstChild(){return this.children[0];},
        removeChild(){this.children.shift();}};
}
function buttons(n){return n.tag==='button'?[n]:(n.children||[]).flatMap(buttons);}
function text(n){return typeof n==='string'?n:(n.children||[]).map(text).join(' ');}
const kernels={A:'6.18.68',B:'6.12.5'};
async function test(current,write) {
    let calls=[],modal,preferred=current,delay;
    const target=current==='A'?'B':'A';
    const rpc={declare:({method})=>async()=>{
        calls.push(method);
        if(method==='status')return {state:'ready',current,preferred,version:8224,numbers:{A:'016',B:'017'},kernels};
        if(method.startsWith('prepare'))preferred=method.slice(-1);
        return {accepted:true};
    }};
    const ui={showModal:(t,e)=>{modal=E('dialog',{},e);},hideModal:()=>{modal=null;}};
    const app=new Function('view','E','_','L','rpc','ui','setTimeout',viewCode)(
        {extend:x=>x},E,x=>x,{hasViewPermission:()=>write},rpc,ui,f=>{delay=f;});
    for(const holds of ['empty','damaged','other']) {
        const one=app.render({state:'single',current,preferred:current,holds});
        assert.equal(buttons(one).length,0);
        assert.match(text(one),/dualboot setup/);
        assert.match(text(one),new RegExp('erases slot '+target));
    }
    const cut=app.render({state:'single',current,preferred:current,holds:'interrupted'});
    assert.match(text(cut),new RegExp('dualboot next '+target));
    assert.doesNotMatch(text(cut),/setup/);
    const now={state:'ready',current,preferred:target,version:8224,kernels};
    assert.match(text(app.render({...now,once:true})),/comes back by itself/);
    assert.match(text(app.render({...now,once:true,older:true})),/cannot keep itself/);
    assert.match(text(app.render({...now,preferred:current,returned:target})),new RegExp('Tried: slot '+target));
    assert.match(text(app.render({state:'onedisk',current})),/one-disk/);
    for(const state of ['blocked','failed','rebooting','onedisk'])assert.equal(buttons(app.render({state})).length,0);
    const root=app.render(await app.load());
    if(!write){assert.equal(buttons(root).length,0);return;}
    const labels=n=>buttons(n).map(b=>b.children[0]);
    assert.deepEqual(labels(root),['Try slot '+target]);
    let trial=app.render({...now,trial:true});
    assert.deepEqual(labels(trial).sort(),['Go back to slot '+target,'Keep slot '+current]);
    const keep=current==='A'?0:1;
    const click=(n,i=0)=>buttons(n)[i].attr.click({currentTarget:{}});
    click(root);click(modal);
    assert.deepEqual(calls,['status']);
    click(root);click(modal,1);
    await Promise.resolve();
    delay();
    await Promise.resolve();
    assert.deepEqual(calls,['status','prepare'+target,'status']);
    assert.equal(buttons(root)[0].children[0],'Reboot into slot '+target);
    click(root);click(modal,1);
    assert.equal(calls.at(-1),'reboot'+target);
    click(trial,keep);click(modal,1);
    assert.equal(calls.at(-1),'keep');
    trial=app.render({...now,trial:true});
    click(trial,1-keep);click(modal,1);
    assert.equal(calls.at(-1),'prepare'+target);
}
Promise.all([test('A',true),test('B',true),test('B',false)]).then(()=>console.log('LuCI mocked actions and permissions passed'));
