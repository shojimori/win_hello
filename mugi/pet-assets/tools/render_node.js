// Dependency-free fallback for machines without Python. Reads the simple
// drawing statements in gen_sprites.py. Run only with trusted local source.
const fs = require('fs'), zlib = require('zlib')
process.chdir(__dirname)
const source = fs.readFileSync('gen_sprites.py','utf8')
const coats = JSON.parse(source.match(/coats = (\{[^}]+\})/)[1].replaceAll('(','[').replaceAll(')',']'))
const poses = JSON.parse(source.match(/poses = (.+)/)[1])
const ink='302331', pink='ff989c', S=4, W=128*S
let pixels
function oval(x,y,w,h,c){
  const color=parseInt(c,16)
  for(let j=Math.round((y-h)*S);j<=Math.round((y+h)*S);j++){
    const r=w*Math.sqrt(Math.max(0,1-((j/S-y)/h)**2))
    pixels.fill(color,j*W+Math.round((x-r)*S),j*W+Math.round((x+r)*S)+1)
  }
}
function blob(x,y,w,h,c){
  oval(x,y,w+1.6,h+1.6,ink)
  oval(x,y,w-1.6,h-1.6,c)
}
function line(c,r,...p){
  for(let i=2;i<p.length;i+=2){
    const x=p[i-2], y=p[i-1], dx=p[i]-x,dy=p[i+1]-y
    const n=Math.ceil(Math.hypot(dx,dy)*S)
    for(let j=0;j<=n;j++)oval(x+j*dx/n,y+j*dy/n,r,r,c)
  }
}
function tri(c,a,b,d,e,f,g){
  const side=(x,y,u,v,i,j)=>(u-x)*(j-y)-(v-y)*(i-x)
  for(let j=Math.min(b,e,g);j<=Math.max(b,e,g);j+=1/S)
    for(let i=Math.min(a,d,f);i<=Math.max(a,d,f);i+=1/S){
      const q=[side(a,b,d,e,i,j),side(d,e,f,g,i,j),side(f,g,a,b,i,j)]
      if(Math.min(...q)>=0||Math.max(...q)<=0)pixels[j*S*W+i*S]=parseInt(c,16)
    }
}
let level=1, body='let x,y,step,lid;\n'
for(const row of source.split('def paint(')[1].split('\n\n')[0].split('\n').slice(1)){
  const s=row.trim(), indent=(row.length-s.length)/4
  if(!s||s.startsWith('#'))continue
  while(level>indent){body+='}\n';level--}
  if(s.endsWith(':')){
    body+=s==='else:'?'else {':s.slice(0,-1).replace(/^elif /,'else if ').replace('if ','if (').replaceAll(' or ',' || ')+'){'
    level++
  }else body+=s+';\n'
}
const paint=eval('(base,mark,bib,pattern,eye,pose)=>{'+body+'}')
function u32(x){const b=Buffer.alloc(4);b.writeUInt32BE(x>>>0);return b}
function chunk(type,data){
  const b=Buffer.concat([Buffer.from(type),data])
  let crc=-1
  for(const v of b){
    crc^=v
    for(let k=0;k<8;k++)crc=(crc>>>1)^((crc&1)?0xedb88320:0)
  }
  return Buffer.concat([u32(data.length),b,u32(~crc)])
}
function png(path,w,h,data){
  const rows=[]
  for(let y=0;y<h;y++)rows.push(Buffer.from([0]),data.subarray(y*w*4,(y+1)*w*4))
  fs.writeFileSync(path,Buffer.concat([Buffer.from('89504e470d0a1a0a','hex'),
    chunk('IHDR',Buffer.concat([u32(w),u32(h),Buffer.from([8,6,0,0,0])])),
    chunk('IDAT',zlib.deflateSync(Buffer.concat(rows))),chunk('IEND',Buffer.alloc(0))]))
}
const keys=Object.keys(coats), width=128*poses.length, height=128*keys.length
const sheet=Buffer.alloc(width*height*4)
for(const [k,key] of keys.entries()){
  fs.mkdirSync('sprites/'+key,{recursive:true})
  for(const [p,name] of poses.entries()){
    pixels=new Uint32Array(W*W)
    paint(...coats[key],name)
    const rgba=Buffer.alloc(128*128*4)
    for(let y=0;y<128;y++)for(let x=0;x<128;x++){
      let r=0,g=0,b=0,n=0
      for(let j=0;j<S;j++)for(let i=0;i<S;i++){
        const v=pixels[(y*S+j)*W+x*S+i]
        if(v){n++;r+=v>>16;g+=v>>8&255;b+=v&255}
      }
      if(n){
        if(!x||!y||x===127||y===127)throw Error('clipped '+key+name)
        rgba.set([Math.round(r/n),Math.round(g/n),Math.round(b/n),Math.round(n*255/S/S)],(y*128+x)*4)
      }
    }
    png('sprites/'+key+'/'+name+'.png',128,128,rgba)
    for(let y=0;y<128;y++)rgba.copy(sheet,((k*128+y)*width+p*128)*4,y*512,(y+1)*512)
  }
}
png('preview.png',width,height,sheet)
