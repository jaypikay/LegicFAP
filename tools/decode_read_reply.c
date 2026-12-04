#include <stdio.h>
#include "legic_prng.h"
#include "legic_crc.h"
static void ks_after_connect(LegicPrng*p,int iv){ // mirror legic_connect + legic_read(idx0) up to rx
  lprng_init(p,iv); lprng_forward(p,2);
  for(int i=0;i<6;i++) lprng_forward(p,1);   // type rx frame (6 slots)
  lprng_forward(p,3);
  for(int i=0;i<6;i++) lprng_forward(p,1);   // ack tx (6 bits)
  lprng_forward(p,2);                         // read: before tx
  for(int i=0;i<9;i++) lprng_forward(p,1);    // cmd tx (MIM256: 9 bits)
  lprng_forward(p,2);                         // before rx
}
int main(void){
  unsigned raws[2]={0x5DF, 0x1DF /*second run: slot 11 below thr, slot 9 =4 ->?*/};
  // run1 edges: 55 68 65 67 48 11 45 68 67 8 42 6 ; run2: 65 73 78 67 48 9 55 68 67 4 58 2
  unsigned run1=0x5DF; // slots 0-4,6-8,10
  unsigned run2=0x5DF;
  (void)raws;(void)run2;
  LegicPrng p; ks_after_connect(&p,1);
  unsigned frame=0; for(int i=0;i<12;i++){ frame|=(((run1>>i)&1)^lprng_bit(&p))<<i; lprng_forward(&p,1);}
  unsigned byte=frame&0xFF, crc=frame>>8&0xF;
  unsigned cmd=1; printf("decoded byte %02X crc %X  expected crc %X  (UID0 should be 79)\n",byte,crc,legic_crc4(cmd,9,byte));
  // brute force: which 12-bit raw pattern decodes to 0x79 with right crc?
  unsigned want=0x79; unsigned c=legic_crc4(1,9,want)&0xF; unsigned f=want|c<<8;
  LegicPrng q; ks_after_connect(&q,1); unsigned air=0; for(int i=0;i<12;i++){ air|=(((f>>i)&1)^lprng_bit(&q))<<i; lprng_forward(&q,1);}
  printf("on-air for UID0=79: %03X  bits(slot0..11):",air); for(int i=0;i<12;i++)printf(" %u",air>>i&1); printf("\n");
  return 0;}
