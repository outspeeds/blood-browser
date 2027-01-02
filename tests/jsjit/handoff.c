// What does it cost to hand a run of code to another thread and get it back? Against a plain call.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
static volatile LONG turn; static int spin; static volatile int stop; static LONG zero=0,one=1;
static DWORD WINAPI w(void*x){(void)x;for(;;){int k=0;while(turn!=1){if(stop)return 0;if(k<spin){k++;YieldProcessor();}else WaitOnAddress(&turn,&zero,4,100);}turn=0;WakeByAddressSingle((void*)&turn);}}
static int cmp(const void*a,const void*b){double d=*(double*)a-*(double*)b;return d<0?-1:d>0;}
static double now(void){LARGE_INTEGER a,f;QueryPerformanceCounter(&a);QueryPerformanceFrequency(&f);return a.QuadPart*1e9/f.QuadPart;}
int main(void){static double t[4000];int s[]={0,200,4000};for(int c=0;c<3;c++){spin=s[c];stop=0;turn=0;HANDLE h=CreateThread(0,0,w,0,0,0);
for(int pause=0;pause<2;pause++){int n=pause?300:4000;for(int i=0;i<n;i++){if(pause)Sleep(1);double a=now();turn=1;WakeByAddressSingle((void*)&turn);int k=0;while(turn!=0){if(k<spin){k++;YieldProcessor();}else WaitOnAddress(&turn,&one,4,100);}t[i]=now()-a;}
qsort(t,n,8,cmp);printf("spin %4d %-12s median %6.0f ns, best tenth %6.0f, worst tenth %7.0f\n",spin,pause?"after a rest":"at once",t[n/2],t[n/10],t[n*9/10]);}
stop=1;WaitForSingleObject(h,INFINITE);CloseHandle(h);}}
