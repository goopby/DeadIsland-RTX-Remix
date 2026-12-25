// Smooth normals for Remix. The game's vertex shaders turn the normal into world space on the way to eye space; catch it there and
// send it out as NORMAL. Remix multiplies what it receives by the copy's matrix, keeps that once per mesh, and turns it again for every
// copy (by the inverse transpose), so inverse(M) * transpose(M) * normal is sent. Returns 1 when added, 0 when the mesh has no normal, below 0 when not understood.
static int addNormal(std::vector<DWORD>&t,int view){
    auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};
    if(t.empty()||t[0]!=0xfffe0300)return 0;
    int nIn=-1,row[3]={-1,-1,-1},top=-1;unsigned outs=0,tang=0;size_t firstDcl=0;unsigned taint[32]={}; // 1 = from the normal, 2 = from the tangent
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())return -1;
        if(c==31){if(!firstDcl)firstDcl=i;int us=t[i+1]&31,ix=t[i+1]>>16&15,ty=type(t[i+2]),rg=t[i+2]&0x7ff;
            if(ty==1){if(us==3&&ix==0)nIn=rg;if(us==6&&rg<32)tang|=1u<<rg;if(us==5&&ix>=4&&ix<=6)row[ix-4]=rg;}
            if(ty==6){if(us==3&&ix==0)return 0;if(rg<32)outs|=1u<<rg;}}
        else if(c!=81)for(size_t k=1;k<=n;k++)if((t[i+k]&0x80000000u)&&type(t[i+k])==0)top=std::max(top,(int)(t[i+k]&0x7ff));
        i+=1+n;}
    if(nIn<0||!firstDcl)return 0;if(view<0)return -2;
    size_t at=0;int src=-1;
    for(size_t i=1;i<t.size()&&!at;){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;
        if(c!=31&&c!=81&&n>=2){unsigned v=0;for(size_t k=2;k<=n;k++){DWORD p=t[i+k];int ty=type(p),id=p&0x7ff;if(ty==0&&id<32)v|=taint[id];if(ty==1)v|=id==nIn?1u:id<32&&(tang>>id&1)?2u:0u;if(p&0x2000)k++;}
            if(c==8&&n==3)for(int k=2;k<=3;k++){DWORD a=t[i+k],b=t[i+5-k];if(type(a)==2&&(int)(a&0x7ff)==view&&type(b)==0&&taint[b&31]==1&&(b>>16&0x3f)==0x24&&(b>>24&15)==0){at=i;src=b&0x7ff;}}
            DWORD d=t[i+1];if(type(d)==0&&(d&0x7ff)<32){unsigned&z=taint[d&0x7ff];z=(d>>16&15)==15||(d>>16&7)==7?v:z|v;}}
        i+=1+n;}
    if(!at)return -3;
    int o=0;while(o<12&&(outs>>o&1))o++;const bool copies=row[0]>=0&&row[1]>=0&&row[2]>=0;if(o>11)return -4;if(top+3>31)return -5;
    const DWORD I=0x90000000u,R=0x80000000u,O=0xe0000000u,XYZ=7u<<16,same=0xe4u<<16;auto rep=[](int k){return (DWORD)(k*0x55)<<16;};
    std::vector<DWORD> add;const DWORD a=top+1,b=top+2,l=top+3;
    auto back=[&](DWORD from,DWORD to){ // to = transpose(matrix) * from
        for(DWORD x:std::initializer_list<DWORD>{0x03000005u,R|XYZ|to,I|same|(DWORD)row[0],R|rep(0)|from,0x04000004u,R|XYZ|to,I|same|(DWORD)row[1],R|rep(1)|from,R|same|to,0x04000004u,R|XYZ|to,I|same|(DWORD)row[2],R|rep(2)|from,R|same|to})add.push_back(x);};
    if(copies){back(src,a);back(a,b); // then divide by the squared length of each axis: many floor and wall pieces are stretched unevenly
        for(DWORD x:std::initializer_list<DWORD>{0x03000005u,R|XYZ|l,I|same|(DWORD)row[0],I|same|(DWORD)row[0],0x04000004u,R|XYZ|l,I|same|(DWORD)row[1],I|same|(DWORD)row[1],R|same|l,0x04000004u,R|XYZ|l,I|same|(DWORD)row[2],I|same|(DWORD)row[2],R|same|l})add.push_back(x);
        for(int k=0;k<3;k++)for(DWORD x:std::initializer_list<DWORD>{0x02000006u,R|(1u<<(16+k))|l,R|rep(k)|l})add.push_back(x);
        for(DWORD x:std::initializer_list<DWORD>{0x03000005u,R|XYZ|b,R|same|b,R|same|l})add.push_back(x);
        for(DWORD x:std::initializer_list<DWORD>{0x02000024u,R|XYZ|a,R|same|b,0x02000001u,O|XYZ|(DWORD)o,R|same|a})add.push_back(x);}
    else for(DWORD x:std::initializer_list<DWORD>{0x02000001u,O|XYZ|(DWORD)o,R|same|(DWORD)src})add.push_back(x);
    t.insert(t.begin()+at,add.begin(),add.end());
    const DWORD dcl[3]={0x0200001fu,0x80000003u,O|XYZ|(DWORD)o};t.insert(t.begin()+firstDcl,dcl,dcl+3);
    return 1;
}
