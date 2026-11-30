#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "net.h"
#include "dhcp.h"
#include "dns.h"
#include "http.h"
#include "udp.h"
#include "tcp.h"

/* ---- stubs for the kernel ---- */
void (*sched_idle_hook)(void); void (*input_idle_hook)(void);
static uint64_t fake_ticks;
uint64_t timer_get_ticks(void){return fake_ticks;}
int input_take_interrupt(void){return 0;}
void serial_print(const char*s){(void)s;}
void tls_random(uint8_t*b,size_t n){for(size_t i=0;i<n;i++)b[i]=(uint8_t)rand();} void*tls_alloc(size_t n){return calloc(1,n);} void tls_free(void*p){free(p);}
static int quiet=1;
void vga_print(const char*s){ if(!quiet) fputs(s,stdout);} void vga_print_int(int n){ if(!quiet) printf("%d",n);}
int e1000_init(void){return 0;}
const uint8_t*e1000_mac(void){static uint8_t m[6]={2,0,0,0,0,1};return m;}
int e1000_link_up(void){return 1;} int e1000_irq_line(void){return 11;} uint32_t e1000_irq_count(void){return 0;}
void e1000_get_stats(void*o){memset(o,0,16);} void e1000_location(uint8_t*a,uint8_t*b,uint8_t*c){*a=*b=*c=0;}

/* ---- fake wire ---- */
static uint8_t wq[256][1600]; static int wql[256]; static int wqh, wqt;
static void queue_frame(const uint8_t*f,int len){ memcpy(wq[wqt&255],f,len); wql[wqt&255]=len; wqt++; }
void e1000_poll(void(*h)(uint8_t*,uint16_t)){ while(wqh<wqt){ uint8_t b[1600]; int l=wql[wqh&255]; memcpy(b,wq[wqh&255],l); wqh++; h(b,l);} }

static int fails;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)

static const uint8_t pmac[6]={0x52,0x55,10,0,2,2};
static const uint8_t srv_ip[4]={10,0,2,2}, dns_ip[4]={10,0,2,3}, far_ip[4]={93,184,216,34};
static uint8_t client_ip[4]={10,0,2,15};
static int bad_csum;
static uint16_t cks(const uint8_t*d,int n){uint32_t s=0;for(int i=0;i+1<n;i+=2)s+=(d[i]<<8)|d[i+1];if(n&1)s+=d[n-1]<<8;while(s>>16)s=(s&0xFFFF)+(s>>16);return ~s;}
static uint16_t pcks(const uint8_t*sip,const uint8_t*dip,int proto,const uint8_t*p,int n){uint8_t ph[12];memcpy(ph,sip,4);memcpy(ph+4,dip,4);ph[8]=0;ph[9]=proto;ph[10]=n>>8;ph[11]=n;uint32_t s=0;for(int i=0;i<12;i+=2)s+=(ph[i]<<8)|ph[i+1];for(int i=0;i+1<n;i+=2)s+=(p[i]<<8)|p[i+1];if(n&1)s+=p[n-1]<<8;while(s>>16)s=(s&0xFFFF)+(s>>16);return ~s;}
static void w16(uint8_t*p,int v){p[0]=v>>8;p[1]=v;} static void w32(uint8_t*p,uint32_t v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
static int r16(const uint8_t*p){return (p[0]<<8)|p[1];} static uint32_t r32(const uint8_t*p){return ((uint32_t)p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3];}

static void send_ip(const uint8_t*dmac,const uint8_t*sip,const uint8_t*dip,int proto,const uint8_t*pl,int n){
  uint8_t f[1600]; static int id=100; memcpy(f,dmac,6); memcpy(f+6,pmac,6); f[12]=8;f[13]=0;
  uint8_t*ip=f+14; ip[0]=0x45;ip[1]=0;w16(ip+2,20+n);w16(ip+4,id++);w16(ip+6,0);ip[8]=64;ip[9]=proto;w16(ip+10,0);memcpy(ip+12,sip,4);memcpy(ip+16,dip,4);w16(ip+10,cks(ip,20));
  memcpy(ip+20,pl,n); queue_frame(f,14+20+n);
}
static const uint8_t cmac[6]={2,0,0,0,0,1}, bmac[6]={255,255,255,255,255,255};
static void send_udp(const uint8_t*dmac,const uint8_t*sip,const uint8_t*dip,int sp,int dp,const uint8_t*d,int n){
  uint8_t u[1600]; w16(u,sp);w16(u+2,dp);w16(u+4,8+n);w16(u+6,0);memcpy(u+8,d,n); w16(u+6,pcks(sip,dip,17,u,8+n)); send_ip(dmac,sip,dip,17,u,8+n);
}

/* ---- peer: DHCP ---- */
static int drop_discover=1; static int dhcp_xid_seen;
static void peer_dhcp(const uint8_t*p,int len){
  if(len<241||p[0]!=1) return; int type=0; for(int i=240;i<len;){int c=p[i++]; if(c==0)continue; if(c==255)break; int l=p[i++]; if(c==53)type=p[i]; i+=l;}
  if(type==1&&drop_discover){drop_discover=0;return;}
  if(type!=1&&type!=3) return;
  uint8_t m[400]; memset(m,0,sizeof m); m[0]=2;m[1]=1;m[2]=6; memcpy(m+4,p+4,4); m[16]=10;m[17]=0;m[18]=2;m[19]=77; memcpy(m+28,p+28,6); w32(m+236,0x63825363);
  int o=240; m[o++]=53;m[o++]=1;m[o++]=type==1?2:5; m[o++]=54;m[o++]=4;memcpy(m+o,srv_ip,4);o+=4; m[o++]=1;m[o++]=4;m[o++]=255;m[o++]=255;m[o++]=255;m[o++]=0;
  m[o++]=3;m[o++]=4;memcpy(m+o,srv_ip,4);o+=4; m[o++]=6;m[o++]=4;memcpy(m+o,dns_ip,4);o+=4; m[o++]=51;m[o++]=4;w32(m+o,3600);o+=4; m[o++]=255;
  if(type==3){ client_ip[0]=10;client_ip[1]=0;client_ip[2]=2;client_ip[3]=77; }
  send_udp(bmac,srv_ip,(uint8_t[]){255,255,255,255},67,68,m,o);
}

/* ---- peer: DNS ---- */
static int drop_dns=1;
static void peer_dns(const uint8_t*src,int sport,const uint8_t*p,int len){
  if(len<12)return; if(drop_dns){drop_dns=0;return;}
  char name[256]; int n=0, i=12; while(p[i]){int l=p[i++]; if(n)name[n++]='.'; memcpy(name+n,p+i,l); n+=l; i+=l;} name[n]=0; i++; int qend=i+4;
  uint8_t r[512]; memset(r,0,sizeof r); memcpy(r,p,2); memcpy(r+12,p+12,qend-12); int o=qend; w16(r+4,1);
  if(!strcmp(name,"example.test")||!strcmp(name,"far.test")){
    r[2]=0x81;r[3]=0x80; w16(r+6,2);
    r[o++]=0xC0;r[o++]=0x0C; w16(r+o,5);o+=2; w16(r+o,1);o+=2; w32(r+o,60);o+=4; w16(r+o,11);o+=2; memcpy(r+o,"\4real\4test\0",11); o+=11;       /* CNAME */
    r[o++]=0xC0;r[o++]=0x0C; w16(r+o,1);o+=2; w16(r+o,1);o+=2; w32(r+o,60);o+=4; w16(r+o,4);o+=2; memcpy(r+o,far_ip,4);o+=4;     /* A */
  } else { r[2]=0x81;r[3]=0x83; }                                                                                           /* NXDOMAIN */
  send_udp(pmac,dns_ip,client_ip,53,sport,r,o);
}

/* ---- peer: TCP web server ---- */
static struct { int active; uint8_t sip[4]; uint16_t cport,sport; uint32_t iss, rcv_nxt; char req[1024]; int req_len, responded;
  uint8_t *resp; uint32_t resp_len, sent, acked; int fin_sent, fin_acked, segno; uint64_t last; } pt;
static int drop_syn, drop_data, drop_seg_no=-1, drop_seg_done;
static int peer_tick_enabled=1;
static void tcp_out(uint32_t seq,uint32_t ack,int flags,const uint8_t*d,int n,int mss){
  uint8_t s[1600]; int hl=mss?24:20; w16(s,pt.sport);w16(s+2,pt.cport);w32(s+4,seq);w32(s+8,ack);s[12]=(hl/4)<<4;s[13]=flags;w16(s+14,65535);w16(s+16,0);w16(s+18,0);
  if(mss){s[20]=2;s[21]=4;w16(s+22,1460);} if(n)memcpy(s+hl,d,n); w16(s+16,pcks(pt.sip,client_ip,6,s,hl+n)); send_ip(cmac,pt.sip,client_ip,6,s,hl+n);
}
static void peer_more(void){
  while(pt.sent<pt.resp_len && pt.sent-pt.acked<6000){ uint32_t n=pt.resp_len-pt.sent; if(n>1000)n=1000;
    if(pt.segno==drop_seg_no&&!drop_seg_done){drop_seg_done=1;} else tcp_out(pt.iss+1+pt.sent,pt.rcv_nxt,0x18,pt.resp+pt.sent,n,0);
    pt.sent+=n; pt.segno++; pt.last=fake_ticks; }
  if(pt.sent==pt.resp_len&&!pt.fin_sent&&pt.responded){ tcp_out(pt.iss+1+pt.resp_len,pt.rcv_nxt,0x11,0,0,0); pt.fin_sent=1; pt.last=fake_ticks; }
}
static uint8_t big[70000]; static uint8_t respbuf[70000];
static int expected_len; static uint8_t expected[70000];
static void build_response(void){
  char path[128]; sscanf(pt.req,"GET %127s",path); char hdr[512]; uint8_t*b=respbuf; int n=0; expected_len=0;
  #define BODY(len) for(int i=0;i<(len);i++) big[i]=(uint8_t)('A'+(i*7)%26)
  if(!strcmp(path,"/small")||!strcmp(path,"/big")||!strcmp(path,"/trunc")){
    int len=!strcmp(path,"/big")?60000:3000; BODY(len); int send_len=!strcmp(path,"/trunc")?2000:len;
    n=sprintf(hdr,"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\ncontent-length: %d\r\nConnection: close\r\n\r\n",len); memcpy(b,hdr,n); memcpy(b+n,big,send_len); n+=send_len;
    memcpy(expected,big,len); expected_len=len;
  } else if(!strcmp(path,"/chunked")){
    BODY(2005); n=sprintf(hdr,"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"); memcpy(b,hdr,n);
    n+=sprintf((char*)b+n,"2bc\r\n"); memcpy(b+n,big,700);n+=700; n+=sprintf((char*)b+n,"\r\n514\r\n"); memcpy(b+n,big+700,1300);n+=1300; n+=sprintf((char*)b+n,"\r\n5;foo=bar\r\n"); memcpy(b+n,big+2000,5);n+=5; n+=sprintf((char*)b+n,"\r\n0\r\n\r\n");
    memcpy(expected,big,2005); expected_len=2005;
  } else if(!strcmp(path,"/eof")){ BODY(2500); n=sprintf(hdr,"HTTP/1.1 200 OK\r\n\r\n"); memcpy(b,hdr,n); memcpy(b+n,big,2500); n+=2500; memcpy(expected,big,2500); expected_len=2500; }
  else if(!strcmp(path,"/redir")){ n=sprintf(hdr,"HTTP/1.1 302 Found\r\nLocation: /small\r\nContent-Length: 0\r\n\r\n"); memcpy(b,hdr,n); BODY(3000); memcpy(expected,big,3000); expected_len=3000; }
  else if(!strcmp(path,"/redir-abs")){ n=sprintf(hdr,"HTTP/1.1 301 Moved\r\nLocation: http://far.test/small\r\nContent-Length: 0\r\n\r\n"); memcpy(b,hdr,n); BODY(3000); memcpy(expected,big,3000); expected_len=3000; }
  else if(!strcmp(path,"/https")){ n=sprintf(hdr,"HTTP/1.1 301 Moved\r\nLocation: https://far.test/x\r\n\r\n"); memcpy(b,hdr,n); }
  else if(!strcmp(path,"/redir-loop")){ n=sprintf(hdr,"HTTP/1.1 302 Found\r\nLocation: /redir-loop\r\n\r\n"); memcpy(b,hdr,n); }
  else { n=sprintf(hdr,"HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\nnope"); memcpy(b,hdr,n); }
  pt.resp=respbuf; pt.resp_len=n; pt.sent=pt.acked=0; pt.fin_sent=pt.fin_acked=0; pt.segno=0; pt.responded=1;
}
static void peer_tcp(const uint8_t*sip,const uint8_t*dip,const uint8_t*s,int len){
  (void)sip; int hl=(s[12]>>4)*4; int flags=s[13]; uint32_t seq=r32(s+4),ack=r32(s+8); int dl=len-hl;
  if(pcks(sip,dip,6,s,len)!=0) bad_csum++;
  if(flags&0x02){ if(drop_syn>0){drop_syn--;return;} memset(&pt,0,sizeof pt); pt.active=1; memcpy(pt.sip,dip,4); pt.cport=r16(s); pt.sport=r16(s+2); pt.iss=0x1000; pt.rcv_nxt=seq+1;
    tcp_out(pt.iss,pt.rcv_nxt,0x12,0,0,1); return; }
  if(!pt.active) return;
  if(flags&0x04){pt.active=0;return;}
  if(dl>0 && drop_data>0){drop_data--;return;}
  if(flags&0x10){ uint32_t off=ack-(pt.iss+1); if(pt.responded){ if(off<=pt.resp_len && off>pt.acked){pt.acked=off;pt.last=fake_ticks;} if(pt.fin_sent && ack==pt.iss+1+pt.resp_len+1) pt.fin_acked=1; } }
  if(dl>0){ if(seq==pt.rcv_nxt){ memcpy(pt.req+pt.req_len,s+hl,dl); pt.req_len+=dl; pt.req[pt.req_len]=0; pt.rcv_nxt+=dl; tcp_out(pt.iss+1+(pt.responded?pt.sent:0),pt.rcv_nxt,0x10,0,0,0);
      if(!pt.responded && strstr(pt.req,"\r\n\r\n")) build_response(); } else tcp_out(pt.iss+1,pt.rcv_nxt,0x10,0,0,0); }
  if(flags&0x01){ if(seq+dl==pt.rcv_nxt){ pt.rcv_nxt++; } tcp_out(pt.iss+1+(pt.responded?pt.resp_len+(pt.fin_sent?1:0):0),pt.rcv_nxt,0x10,0,0,0); }
  if(pt.responded) peer_more();
}
static void peer_tick(void){ if(pt.active&&pt.responded&&peer_tick_enabled&&((pt.sent>pt.acked)||(pt.fin_sent&&!pt.fin_acked))&&fake_ticks-pt.last>120){ pt.sent=pt.acked; pt.fin_sent=0; pt.last=fake_ticks; peer_more(); } }
void net_host_wait_tick(void){ fake_ticks++; peer_tick(); }

/* ---- peer entry: everything the stack sends ---- */
int e1000_send(const void*fp,uint16_t len){
  const uint8_t*f=fp; int type=r16(f+12);
  if(type==0x0806){ if(len>=42&&r16(f+20)==1){ const uint8_t*t=f+38; if(!memcmp(t,srv_ip,4)||!memcmp(t,dns_ip,4)){ uint8_t a[60]={0}; memcpy(a,f+6,6);memcpy(a+6,pmac,6);a[12]=8;a[13]=6;a[15]=1;a[16]=8;a[18]=6;a[19]=4;a[21]=2; memcpy(a+22,pmac,6);memcpy(a+28,t,4);memcpy(a+32,f+22,6);memcpy(a+38,f+28,4); queue_frame(a,60);} } return 0; }
  if(type!=0x0800) return 0;
  const uint8_t*ip=f+14; if(cks(ip,20)!=0) bad_csum++;
  int tot=r16(ip+2), proto=ip[9]; const uint8_t*pl=ip+20; int pn=tot-20;
  if(proto==17){ if(r16(pl+6)&&pcks(ip+12,ip+16,17,pl,r16(pl+4))!=0) bad_csum++;
    int dp=r16(pl+2); if(dp==67) peer_dhcp(pl+8,r16(pl+4)-8); else if(dp==53) peer_dns(ip+12,r16(pl),pl+8,r16(pl+4)-8); }
  else if(proto==6){ if(!memcmp(ip+16,srv_ip,4)||!memcmp(ip+16,far_ip,4)) peer_tcp(ip+12,ip+16,pl,pn); }
  else if(proto==1&&pl[0]==8){ uint8_t r[200]; memcpy(r,pl,pn); r[0]=0; w16(r+2,0); w16(r+2,cks(r,pn)); send_ip(f+6,ip+16,ip+12,1,r,pn); }
  return 0;
}

/* ---- sinks ---- */
static uint8_t got[70000]; static size_t got_n;
static int sink(void*c,const uint8_t*d,size_t n){(void)c; if(got_n+n<sizeof got) memcpy(got+got_n,d,n); got_n+=n; return 0;}
static int abort_sink(void*c,const uint8_t*d,size_t n){(void)c;(void)d;(void)n;return 1;}
static int get(const char*url,http_info_t*info){ got_n=0; memset(&pt,0,sizeof pt); return http_get(url,sink,0,info); }
static void reset_faults(void){drop_syn=drop_data=0;drop_seg_no=-1;drop_seg_done=0;}

int main(void){
  net_init(); CHECK(net_ready());
  /* ---- DHCP (first DISCOVER lost, so it must retry) ---- */
  int r=dhcp_start(3,200); CHECK(r==0);
  { const uint8_t*ip=net_ip(); CHECK(ip[0]==10&&ip[3]==77); }
  /* ---- DNS: first query lost; CNAME then A; NXDOMAIN; bad names ---- */
  uint8_t a[4]; r=dns_resolve("example.test",a); CHECK(r==0 && !memcmp(a,far_ip,4));
  r=dns_resolve("nx.test",a); CHECK(r==-2);
  CHECK(dns_resolve("bad..name",a)==-3); CHECK(dns_resolve("",a)==-3);
  CHECK(net_resolve("1.2.3.4",a)==0 && a[3]==4);
  /* ---- ping ---- */
  CHECK(net_ping(srv_ip)==0);
  /* ---- HTTP ---- */
  http_info_t info; uint64_t t0;
  r=get("http://10.0.2.2/small",&info); CHECK(r==0&&info.status==200&&info.body_bytes==3000&&got_n==3000&&!memcmp(got,expected,3000)); CHECK(info.content_length==3000);
  t0=fake_ticks; reset_faults(); drop_syn=1; r=get("http://10.0.2.2/small",&info); CHECK(r==0&&got_n==3000&&!memcmp(got,expected,3000)); CHECK(fake_ticks-t0>=100);   /* SYN retransmit */
  reset_faults(); drop_data=1; r=get("http://10.0.2.2/small",&info); CHECK(r==0&&got_n==3000&&!memcmp(got,expected,3000));                                    /* request retransmit */
  reset_faults(); drop_seg_no=1; r=get("http://10.0.2.2/small",&info); CHECK(r==0&&got_n==3000&&!memcmp(got,expected,3000)); reset_faults();                  /* lost data segment */
  r=get("http://10.0.2.2/chunked",&info); CHECK(r==0&&got_n==2005&&!memcmp(got,expected,2005)&&info.content_length==-1);
  r=get("http://10.0.2.2/eof",&info); CHECK(r==0&&got_n==2500&&!memcmp(got,expected,2500));
  r=get("http://10.0.2.2/redir",&info); CHECK(r==0&&info.redirects==1&&got_n==3000&&!memcmp(got,expected,3000));
  r=get("http://10.0.2.2/redir-abs",&info); CHECK(r==0&&info.redirects==1&&got_n==3000&&!memcmp(got,expected,3000));
  r=get("http://10.0.2.2/https",&info); CHECK(r==HTTP_E_TLS);
  r=get("http://10.0.2.2/redir-loop",&info); CHECK(r==HTTP_E_REDIRECTS);
  r=get("http://10.0.2.2/nothing",&info); CHECK(r==0&&info.status==404&&got_n==4);
  r=get("http://10.0.2.2/trunc",&info); CHECK(r==HTTP_E_IO);
  r=get("http://10.0.2.2/big",&info); CHECK(r==0&&got_n==60000&&!memcmp(got,expected,60000));
  r=get("ftp://x/",&info); CHECK(r==HTTP_E_URL); r=get("https://x/",&info); CHECK(r==HTTP_E_DNS);
  r=get("http://nx.test/",&info); CHECK(r==HTTP_E_DNS);
  memset(&pt,0,sizeof pt); r=http_get("http://10.0.2.2/small",abort_sink,0,&info); CHECK(r==HTTP_E_ABORT);
  /* leak check: many more requests must still get a connection slot */
  for(int i=0;i<12;i++){ r=get("http://10.0.2.2/small",&info); if(r!=0){ CHECK(r==0); break; } }
  CHECK(bad_csum==0);
  printf(fails?"FAILED (%d)\n":"all network tests passed\n",fails); return fails;
}
