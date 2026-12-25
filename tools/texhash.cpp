#define XXH_INLINE_ALL
#include "../src/xxhash.h"
#include <cstdio>
#include <vector>
#include <cstring>
int main(int c,char**v){for(int i=1;i<c;i++){FILE*f=fopen(v[i],"rb");if(!f)continue;fseek(f,0,2);long z=ftell(f);rewind(f);std::vector<char>b(z);fread(b.data(),1,z,f);fclose(f);char*n=(char*)memchr(b.data(),10,z);if(!n)continue;n++;size_t k=b.data()+z-n;printf("%s %016llX %zu\n",v[i],(unsigned long long)XXH3_64bits(n,k),k);}}
