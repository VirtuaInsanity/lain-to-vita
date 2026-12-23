// Direct original SND.BIN extraction using the pinned laingame renderer.
// No source mutation, network, or MP4 transcoding. Output directory must be new.
import { readFileSync, statSync, mkdirSync, writeFileSync } from 'node:fs';
import { resolve, join } from 'node:path';
import { createHash } from 'node:crypto';
import { load_bank, render_seq, write_wav_stereo, SAMPLE_RATE } from '../reference/scripts/psx_sound.mjs';
import { extract_sfx } from '../reference/scripts/extract_sfx.mjs';
import { TRACKS, REVERB } from '../reference/scripts/extract_music.mjs';
const args=process.argv.slice(2);
if(args.length<2||args.length>3||args[2]&&!['sfx','music','both'].includes(args[2]))throw Error('usage: node tools/prepare_psx_sound.mjs SND.BIN new-output [sfx|music|both]');
const [source,out]=args.slice(0,2).map(p=>resolve(p)), mode=args[2]||'both';
if(!statSync(source).isFile()||statSync(source).size>16*1024*1024)throw Error('SND.BIN outside size bound');
const buf=readFileSync(source),sha=createHash('sha256').update(buf).digest('hex');
if(buf.length!==438272||sha!=='b67af2c181fb5f31c3530f9143c9184210ea71bded83bf33b8d569c006004807')throw Error('SND.BIN differs from the verified original Japanese disc');
const b=load_bank(source);
if(b.vab.num_vags!==34||b.seqs.length!==2)throw Error('unexpected original sound bank shape');
mkdirSync(out);
const exported=[];
if(mode!=='music'){
    extract_sfx(null,null,{source,output:out});
    for(let i=0;i<35;i++)exported.push('snd_'+i+'.wav');
}
if(mode!=='sfx')for(let i=0;i<TRACKS.length;i++){
    const t=TRACKS[i],name=t.name+'.wav';
    const p=render_seq(b.seqs[i],b.vab,{length:t.length,fade:t.fade,gain:1,slot_schedule:t.schedule,...REVERB});
    if(p.left.length!==p.right.length||p.left.length!==(t.length+t.fade)*SAMPLE_RATE) throw Error('unexpected sequence render length');
    write_wav_stereo(join(out,name),p.left,p.right,SAMPLE_RATE);
    exported.push(name);
}
const assets=exported.map(name=>{
    const bytes=readFileSync(join(out,name));
    if(bytes.length<44||bytes.toString('ascii',0,4)!=='RIFF'||bytes.readUInt32LE(40)!==bytes.length-44)throw Error('invalid WAV '+name);
    return {name,size:bytes.length,sha256:createHash('sha256').update(bytes).digest('hex'),channels:bytes.readUInt16LE(22),rate:bytes.readUInt32LE(24),frames:(bytes.length-44)/(bytes.readUInt16LE(22)*2)};
});
writeFileSync(join(out,'sound_manifest.json'),JSON.stringify({source_sha256:sha,vags:34,seqs:2,classification:'original SND.BIN decoded/rendered with pinned laingame software SPU; not PS1 recorded output',assets},null,2));
console.log(JSON.stringify({assets:assets.length,source_sha256:sha}));
