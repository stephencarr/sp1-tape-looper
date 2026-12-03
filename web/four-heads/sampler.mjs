import {UsbClient} from '../usb-client.mjs';
import {BleClient, APPLICATION} from '../ble-client.mjs';
import {SERVICE} from '../protocol.mjs';

const names=['Empty','Filter','Echo','Reverb','Wobble'];
const params=[[],['Cutoff','Resonance','Drive','Mix'],['Time','Feedback','Damping','Mix'],
    ['Size','Decay','Damping','Mix'],['Wow rate','Wow depth','Flutter rate','Flutter depth']];
const el=id=>document.getElementById(id);
let client,device,session=0,busy=false,reading=false;
const selectors=[],notes=[];

function controls(){
    el('editor').disabled=!client || busy;
    el('usb').hidden=el('ble').hidden=!!client;
    el('usb').disabled=el('ble').disabled=busy;
    el('disconnect').hidden=!client;
    el('disconnect').disabled=busy;
}
for(let i=0;i<4;i++){
    const row=document.createElement('div'),label=document.createElement('label');
    row.className='slot';label.textContent='Slot '+(i+1);
    const select=document.createElement('select');
    names.forEach((name,k)=>select.add(new Option(name,String(k))));
    select.id='slot'+i;label.htmlFor=select.id;
    const note=document.createElement('small');note.id='params'+i;
    select.setAttribute('aria-describedby',note.id);
    select.onchange=()=>update([i,Number(select.value)]);
    selectors.push(select);notes.push(note);row.append(label,select,note);el('slots').append(row);
}
function paint(data,track){
    if(data.length!==63 || String.fromCharCode(...data.slice(0,4))!=='FHS1' || data[4]!==track)
        throw Error('Unexpected sampler response.');
    const v=new DataView(data.buffer,data.byteOffset,data.byteLength);
    selectors.forEach((s,i)=>{
        const base=32+5*i,kind=data[base];
        if(kind>=names.length) throw Error('Unknown effect in slot '+(i+1));
        s.value=String(kind);
        notes[i].textContent=params[kind].map((p,j)=>p+' '+Math.round(data[base+1+j]*100/255)+'%').join(' · ');
    });
    el('metrics').textContent='Longest render '+v.getUint32(56,true)+' µs / 5333 µs per block · '+
        v.getUint32(52,true)+' missed blocks · '+(v.getUint32(8,true)?'Sample '+v.getUint32(8,true):'Empty track');
    el('status').textContent=!data[60]?'Sample library unavailable. Check the v4 drive setup.':
        data[61]?'Settings save failed. Keep the device powered and check the drive.':
        data[62]?(data[5]?'Playing · stop to save changes.':'Stopped · saving changes.'):
        data[5]?'Playing':'Stopped · settings saved';
}
async function update(change){
    if(!client || busy || (!change && reading))return;
    const active=session,track=Number(el('track').value)-1;
    if(change){busy=true;controls();}else reading=true;
    try{
        const data=await client.request(change?0x71:0x70,change?[track,...change]:[track]);
        if(active===session && (!busy || change) && Number(el('track').value)-1===track)paint(data,track);
    }catch(e){if(active===session)await disconnect(e.message);}
    finally{if(active===session){if(change)busy=false;else reading=false;controls();}}
}
async function disconnect(message='Disconnected'){
    session++;const old=client,peer=device;client=null;device=null;busy=false;reading=false;
    if(peer?.gatt.connected)peer.gatt.disconnect();
    await old?.close();if(client)return;
    selectors.forEach((s,i)=>{s.value='0';notes[i].textContent='';});
    el('metrics').textContent='Disconnected';el('status').textContent=message;controls();
}
async function connect(ble){
    if(busy || client)return;
    const active=++session;
    busy=true;controls();el('status').textContent='Connecting…';
    try{
        if(ble){
            if(!navigator.bluetooth)throw Error('Bluetooth needs a browser with Web Bluetooth, such as Chrome on Pixel.');
            device=await navigator.bluetooth.requestDevice({filters:[{services:[SERVICE]}]});
            device.addEventListener('gattserverdisconnected',()=>{if(active===session)disconnect('Bluetooth disconnected');},{once:true});
            const server=await device.gatt.connect(),service=await server.getPrimaryService(SERVICE);
            client=new BleClient(await service.getCharacteristic(APPLICATION));
        }else client=new UsbClient();
        const caps=await client.connect();
        if(String.fromCharCode(...caps.slice(5,9))!=='FH01')throw Error('This device needs the Four Heads firmware.');
        if(active!==session)return;
        busy=false;controls();await update();
    }catch(e){if(active===session)await disconnect(e.message);}
}
el('usb').onclick=()=>connect(false);el('ble').onclick=()=>connect(true);
el('disconnect').onclick=()=>disconnect();el('track').onchange=()=>update();
setInterval(()=>{if(!document.hidden)update();},700);
controls();
