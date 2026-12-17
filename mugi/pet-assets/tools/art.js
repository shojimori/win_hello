// Coordinates in a 96-unit square. Later layers cover earlier ones.
const fs=require('node:fs')
const palettes={
 shiba:['#ea933e','#bd602d','#fff3d8','#633826'],
 shiro:['#fffaf0','#e9d5bd','#ffffff','#705344'],
 kuro:['#454150','#292733','#fff0d5','#24202b']
}
function dog(p){
 const a=[], e=(c,x,y,w,h=w)=>a.push([c,x,y,w,h]), poly=(c,...points)=>a.push([c,...points])
 const oval=(c,x,y,w,h=w)=>{e(3,x,y,w,h);e(c,x,y,w-2,h-2)}
 const ink='#30212a', blush='#f89380',red='#e34946'
 let sleep=p==='sleep', bored=p==='bored', low=bored||sleep, walk=p.startsWith('walk'), step=p==='walk1'?1:-1
 // curled tail
 let t=low?64:walk?45+step*4:54
 oval(0,19,t,16,15); e(2,16,t-2,10,10);oval(0,22,t+3,9,9);e(1,20,t+5,4)
 if(walk)for(let x of [28,58])oval(1,x-step*8,79,8,7)
 oval(0,42,low?72:walk?63:65,low?34:29,low?15:22)
 e(2,50,low?77:70,19,low?9:14)
 if(walk)for(let x of [29,57])oval(0,x+step*8,81,9,7)
 else if(low){oval(2,41,84,11,5);oval(2,76,84,12,5)}
 else {oval(0,31,77,14,12);for(let x of [48,64])oval(2,x,79,8,10)}
 let x=low?61:walk?62:55,y=sleep?64:bored?59:walk?40+step*2:39
 oval(red,x-3,y+21,22,6);oval('#ffce56',x+3,y+27,5)
 for(let s of [-1,1]){
   let u=x+s*19,v=y-(low?24:31)
   poly(3,u-12,y-10,u-5,v,u+4,v,u+12,y-9)
   e(3,u,v,5,5)
   poly(0,u-10,y-9,u-3,v,u+3,v,u+10,y-9);e(0,u,v,3)
   poly('#f69279',u-6,y-12,u,v+2,u+6,y-12)
 }
 oval(0,x,y,30,25)
 e(2,x+1,y+11,24,12);e(2,x+4,y+6,12,9)
 for(let s of [-1,1]){
   let u=x+4+s*13
   e(blush,u+2*s,y+7,5,2.6)
   if(sleep){e(ink,u,y,5,3);e(0,u,y-2,5,3)}
   else if(bored)e(ink,u,y,4,1.3)
   else {e(2,u,y-8,4,2.4);e(ink,u,y,3.5,4.5);e('#fff',u-1,y-1.5,1.3)}
 }
 let n=x+4
 if(!low){oval(blush,n,y+14,4.6,5)}
 for(let s of [-1,1]){e(ink,n+s*3,y+10,4.3,3.6);e(2,n+s*3,y+8,4.3,3.6)}
 e(ink,n,y+6,5,3.6);e('#fff',n-1,y+5,1.2,.7)
 if(sleep)for(let [u,v,k] of [[65,25,1],[77,9,1.4]])
 poly('#526fa6',u,v,u+9*k,v,u+9*k,v+2*k,u+4*k,v+8*k,u+9*k,v+8*k,u+9*k,v+10*k,u,v+10*k,u,v+8*k,u+5*k,v+2*k,u,v+2*k)
 return a
}
let bone=[]
for(let [c,r] of [['#402e36',15],['#ffe0a4',11],['#fffdf2',8]]){
 let d=r-3
 bone.push([c,20-d,20+d,20+d,20-d,76+d,76-d,76-d,76+d])
 for(let i of [20,76])for(let s of [-1,1])bone.push([c,i+s*5,i-s*5,r,r])
}
const poses=Object.fromEntries(['sit','walk1','walk2','bored','sleep'].map(p=>[p,dog(p)]))
fs.writeFileSync('art.json',JSON.stringify({palettes,poses,bone},(k,v)=>v).replaceAll('],[','],\n[')+'\n')
