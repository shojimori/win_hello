// Node-only build for environments without Pillow.
const fs=require('node:fs'),z=require('node:zlib'),art=require('./art.json')
function render(layers,n,palette=[]){
 const out=Buffer.alloc(n*n*4),s=768/n
 for(const [key,...coords] of layers){
  const rgb=parseInt((palette[key]??key).slice(1),16)
  const [cx,cy,w,h]=coords
  // Store each supersample before reducing.
  for(let j=0;j<768;j++){
   let y=(j+.5)/8,edges=[]
   if(coords.length===4){
    if(Math.abs(y-cy)>=h)continue
    let dx=w*Math.sqrt(1-((y-cy)/h)**2)
    edges=[cx-dx,cx+dx]
   }else{
    for(let i=0;i<coords.length;i+=2){
     let k=(i+2)%coords.length,a=coords[i+1],b=coords[k+1]
     if((a>y)!==(b>y))edges.push(coords[i]+(y-a)*(coords[k]-coords[i])/(b-a))
    }
    edges.sort((a,b)=>a-b)
   }
   for(let i=0;i<edges.length;i+=2)
    surface.fill(rgb+1,j*768+Math.round(edges[i]*8),j*768+Math.round(edges[i+1]*8))
  }
 }
 for(let i=0;i<n*n;i++){
  let r=0,g=0,b=0,a=0
  for(let y=0;y<s;y++)for(let x=0;x<s;x++){
   let v=surface[(Math.floor(i/n)*s+y)*768+i%n*s+x]-1
   if(v>=0){r+=v>>16;g+=v>>8&255;b+=v&255;a++}
  }
  if(a)out.set([r/a,g/a,b/a,255*a/(s*s)].map(Math.round),4*i)
 }
 surface.fill(0)
 return out
}
const surface=new Uint32Array(768*768)
function png(file,w,h,bytes){
 const be=v=>{let b=Buffer.alloc(4);b.writeUInt32BE(v);return b}
 function chunk(id,...parts){
  let d=Buffer.concat([Buffer.from(id),...parts])
  return Buffer.concat([be(d.length-4),d,be(z.crc32(d))])
 }
 let raw=Buffer.alloc((w*4+1)*h)
 for(let i=0;i<h;i++)bytes.copy(raw,i*(4*w+1)+1,i*w*4,(i+1)*w*4)
 fs.writeFileSync(file,Buffer.concat([Buffer.from('89504e470d0a1a0a','hex'),
 chunk('IHDR',be(w),be(h),Buffer.from([8,6,0,0,0])),chunk('IDAT',z.deflateSync(raw)),chunk('IEND')]))
}
const sheet=Buffer.alloc(480*288*4)
Object.entries(art.palettes).forEach(([id,p],row)=>{
 let dir='sprites/dog/'+id
 fs.mkdirSync(dir,{recursive:true})
 Object.entries(art.poses).forEach(([pose,l],col)=>{
  let d=render(l,96,p)
  png(dir+'/'+pose+'.png',96,96,d)
  for(let i=0;i<96;i++)d.copy(sheet,4*((row*96+i)*480+col*96),384*i,384*i+384)
 })
})
png('preview.png',480,288,sheet)
let cur=Buffer.from([0,0,2,0,2,0,...Array(32).fill(0)])
for(let [index,n] of [32,48].entries()){
 let d=render(art.bone,n),stride=Math.ceil(n/32)*4,block=Buffer.alloc(40+d.length+stride*n)
 block.set([40,0,0,0,n,0,0,0,2*n,0,0,0,1,0,32])
 block.writeUInt32LE(d.length,20)
 for(let y=0;y<n;y++)for(let x=0;x<n;x++){
  let i=((n-1-y)*n+x)*4
  block.set([d[i+2],d[i+1],d[i],d[i+3]],40+4*(y*n+x))
  if(!d[i+3])block[40+d.length+y*stride+(x>>3)]|=128>>(x%8)
 }
 let k=6+16*index
 cur.set([n,n,0,0,n/8,0,n/8,0],k)
 cur.writeUInt32LE(block.length,k+8);cur.writeUInt32LE(cur.length,k+12)
 cur=Buffer.concat([cur,block])
}
fs.writeFileSync('bone.cur',cur)
