/* Control-path tests. Compile as a standalone C file.
 * The separate emulator test exercises real ColdFire kernels. */
#include <assert.h>
#include <stdio.h>
#include "../shared/ot_filter.c"
#include "../digifilter-dt/ot_mode.c"

static int processed;
static void mute(int *audio, int n)
{
    processed++;
    for (int i = 0; i < n; ++i) audio[i] = 0;
}
#define KERNEL(name) \
void name(int *a,int n,const int *c,int *s){mute(a,n);} \
void name##_ramp(int *a,const int *c,int *s){mute(a,32);}
KERNEL(ot_lp)
KERNEL(ot_hp)

int df_clampi(int x, int lo, int hi) {return x < lo ? lo : x > hi ? hi : x;}

int main(void)
{
    unsigned short params[64] = {0};
    for (int k=0; k<128; ++k) {
        struct ot_env env = {0};
        params[OT_ATK_SLOT-0x19] = params[OT_DEC_SLOT-0x19] = k<<8;
        triggered = 1;
        for (int n=1; n<=2*duration(k); n++) {
            step_envelope(&env,(unsigned char *)params,0);
            triggered = 0;
            int d = duration(k);
            assert(env.level == (n<=d ? n*ENV_ONE/d : ENV_ONE-(n-d)*ENV_ONE/d));
        }
        assert(env.phase == 0);
    }
    for (int weight=1; weight<8; weight++)
        for (int a=-(1<<27); a<=1<<27; a+=1<<26)
            for (int b=-(1<<27); b<=1<<27; b+=1<<26)
                assert(fade(a,b,weight)==((long long)a*(8-weight)+(long long)b*weight+4)>>3);
    assert(fade(-1,-1,4)==-1 && fade(3,3,4)==3);
    int audio[32]={1234567};
    struct ot_filter_params p={.width=32,.hp24=1,.lp24=1,.q_target=3};
    ot_filter_reset(0);
    ot_filter_run(0,audio,&p);
    assert(!audio[0] && processed==2);
    for (int i=0;i<256;i++) {
        p.base=i&1;
        p.width=i&1 ? 127 : 32;
        p.dist=i%128;
        p.resonance=i%128;
        ot_filter_run(0,audio,&p);
        assert(voices[0].drive==p.dist);
        for (int j=0;j<4;j++)
            assert((voices[0].section[j].frequency>=0)==(j<2 ? p.base : !p.base));
    }
    voices[0].section[0].state[0]=1000000;
    ot_filter_run(0,audio,&p);
    assert(voices[0].section[0].state[0]==1000000);
    ot_filter_reset(1);
    for (int f=0;f<128;f++) {
        int previous=0;
        for (int q=0;q<128;q++) {
            struct ot_section *s=&voices[1].section[0];
            render_section(s,ot_lp,ot_lp_ramp,audio,f,q);
            if (q) assert(s->coef.c1>previous);
            previous=s->coef.c1;
        }
        if (f) assert(ot_svf[f][0][0] < ot_svf[f-1][0][0]);
    }
    /* Envelope depth spans +-127 at DPTH 0 and 127. */
    {
        unsigned char pbuf[0x44 + 106] = {0};
        unsigned char *vp = pbuf + 0x44;
        vp[0] = DF_OT_TYPE;
        *(unsigned short *)(vp + 2 * (OT_WIDTH_SLOT - 0x19)) = 127 << 8;
        *(unsigned short *)(vp + 2 * (OT_DEC_SLOT - 0x19)) = 10 << 8;
        *(unsigned short *)(vp + 2 * (OT_DEPTH_SLOT - 0x19)) = 127 << 8;
        triggered = 1;
        df_ot_render(vp, audio, 0, 1);
        assert(voices[0].section[0].frequency == 127);
        *(unsigned short *)(vp + 2 * (OT_BASE_SLOT - 0x19)) = 127 << 8;
        *(unsigned short *)(vp + 2 * (OT_DEPTH_SLOT - 0x19)) = 0;
        triggered = 1;
        df_ot_render(vp, audio, 0, 1);
        assert(voices[0].section[0].frequency == -1);
    }
    puts("PASS envelope, fades, entry, switching, DIST, tail and Q");
}
