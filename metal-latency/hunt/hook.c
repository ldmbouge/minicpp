#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <execinfo.h>
#include <dlfcn.h>
static char* my_getenv(const char* n){
  char* r=getenv(n);
  if(n && (strncmp(n,"AGX",3)==0 || strncmp(n,"MTL",3)==0 || strncmp(n,"IOGPU",5)==0)){
    fprintf(stderr,"[getenv] %s -> %s\n", n, r?r:"(null)");
    if(strstr(n,"PRIORITY")){ void* bt[12]; int k=backtrace(bt,12); backtrace_symbols_fd(bt,k,2); }
  }
  return r;
}
__attribute__((used)) static struct { const void* rep; const void* orig; } interposers[] __attribute__((section("__DATA,__interpose"))) = { {(const void*)my_getenv,(const void*)getenv} };
