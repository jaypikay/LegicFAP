// Which keystream offset k on the card side turns the second read command into
// the observed reply? Prints the on-air reply for k = -3..3. Hardware: DE7 = k +1.
// gcc -I core tools/keystream_offset.c core/legic_prng.c core/legic_crc.c
#include <stdio.h>
#include <string.h>
#include "legic_prng.h"
#include "legic_crc.h"
// Mirror the reader through connect + read(0) + read(1) tx; card side may forward k extra
// steps before decoding read(1)'s command. Report the raw reply it would send.
int main(void){
  uint8_t mem[256]; FILE*f=fopen("/home/jpk/workspace/nfc/dumps/hf-legic-7919687D-dump.bin","rb"); fread(mem,1,256,f); fclose(f);
  for(int k=-3;k<=3;k++){
    LegicPrng r; lprng_init(&r,1); lprng_forward(&r,2);
    lprng_forward(&r,6); lprng_forward(&r,3);            // type rx, then +3
    lprng_forward(&r,6);                                 // ack tx
    lprng_forward(&r,2); lprng_forward(&r,9); lprng_forward(&r,2); // read0: +2, cmd 9, +2
    lprng_forward(&r,12); lprng_forward(&r,1);           // read0 reply 12, +1
    lprng_forward(&r,2);                                 // read1: +2 before cmd
    // reader's raw cmd for idx 1
    uint32_t cmd=(1<<1)|1, raw=0; LegicPrng t=r;
    for(int i=0;i<9;i++){ raw|=(((cmd>>i)&1)^lprng_bit(&t))<<i; lprng_forward(&t,1);}
    // card: keystream shifted by k at command start
    LegicPrng c; lprng_init(&c,1); lprng_forward(&c,2+6+3+6+2+9+2+12+1+2);
    if(k>0) lprng_forward(&c,k);
    if(k<0){ lprng_init(&c,1); lprng_forward(&c,2+6+3+6+2+9+2+12+1+2+k); }
    uint32_t dec=0; for(int i=0;i<9;i++){ dec|=(((raw>>i)&1)^lprng_bit(&c))<<i; lprng_forward(&c,1);}
    if(!(dec&1)){ printf("k=%+d card decodes 0x%03X (write header, no reply)\n",k,dec); continue; }
    uint8_t a=dec>>1, v=mem[a]; uint8_t crc=legic_crc4(dec,9,v);
    lprng_forward(&c,2);
    uint32_t f2=v|crc<<8, air=0; for(int i=0;i<12;i++){ air|=(((f2>>i)&1)^lprng_bit(&c))<<i; lprng_forward(&c,1);}
    printf("k=%+d card decodes READ %3u -> byte %02X, on air %03X%s\n",k,a,v,air, air==0xDE7?"   <== matches DE7":"");
  }
}
