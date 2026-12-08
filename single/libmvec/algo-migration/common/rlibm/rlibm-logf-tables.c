/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2023 Santosh Nagarakatte, Jay Lim, Sehyeok Park, and Mridul Aanjaneya, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/log.h, tables __log_oneByF[128] and
   rlibm_lnF[128], commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../../LICENSES.md */

/* rlibm logf constant data: the two 128-entry double lookup tables of the
   upstream rlibm_logf(), copied value for value from libm/log.h (MIT, see the
   notice above), each carried as an f32 hi/lo pair so that the cells can do
   the range reduction and the additive constant in pure f32 arithmetic
   (stage-4 opt-00).  hi = (float)v and lo = (float)(v - hi); hi + lo keeps the
   source's double value to within 1.7e-15 relative, i.e. well below the f32
   double-word working precision of the cells.  Data only -- no code, no
   macros, no per-LMUL state -- shared by the four cells in
   ../../logf/rlibm-logf_m{1,2,4,8}.c, which see the declarations in
   ../../header/rlibm-logf.h.  Every array is indexed by FIndex = (m >> 45),
   the seven leading fraction bits of the normalized x' in [1, 2); the range
   reduction and the polynomial that consume them are described in
   ../../header/rlibm-logf.h.

   表项数=128  rlibm_logf_oneByF_hi[128]: 1 / F, high f32 word
   表项数=128  rlibm_logf_oneByF_lo[128]: 1 / F, low f32 word
   表项数=128  rlibm_logf_lnF_hi[128]   : log(F), high f32 word
   表项数=128  rlibm_logf_lnF_lo[128]   : log(F), low f32 word */

#include "../../header/rlibm-logf.h"

/* 1/F, high word: (float)__log_oneByF[FIndex].   */
const float rlibm_logf_oneByF_hi[128] = {
  0x1p+0f, 0x1.fc07fp-1f, 0x1.f81f82p-1f, 0x1.f4465ap-1f,                                /*   0 */
  0x1.f07c2p-1f, 0x1.ecc07cp-1f, 0x1.e9131ap-1f, 0x1.e573acp-1f,                         /*   4 */
  0x1.e1e1e2p-1f, 0x1.de5d6ep-1f, 0x1.dae608p-1f, 0x1.d77b66p-1f,                        /*   8 */
  0x1.d41d42p-1f, 0x1.d0cb58p-1f, 0x1.cd8568p-1f, 0x1.ca4b3p-1f,                         /*  12 */
  0x1.c71c72p-1f, 0x1.c3f8fp-1f, 0x1.c0e07p-1f, 0x1.bdd2b8p-1f,                          /*  16 */
  0x1.bacf92p-1f, 0x1.b7d6c4p-1f, 0x1.b4e81cp-1f, 0x1.b20364p-1f,                        /*  20 */
  0x1.af286cp-1f, 0x1.ac5702p-1f, 0x1.a98ef6p-1f, 0x1.a6d01ap-1f,                        /*  24 */
  0x1.a41a42p-1f, 0x1.a16d4p-1f, 0x1.9ec8eap-1f, 0x1.9c2d14p-1f,                         /*  28 */
  0x1.99999ap-1f, 0x1.970e5p-1f, 0x1.948b1p-1f, 0x1.920fb4p-1f,                          /*  32 */
  0x1.8f9c18p-1f, 0x1.8d3018p-1f, 0x1.8acb9p-1f, 0x1.886e6p-1f,                          /*  36 */
  0x1.861862p-1f, 0x1.83c978p-1f, 0x1.818182p-1f, 0x1.7f406p-1f,                         /*  40 */
  0x1.7d05f4p-1f, 0x1.7ad22p-1f, 0x1.78a4c8p-1f, 0x1.767dcep-1f,                         /*  44 */
  0x1.745d18p-1f, 0x1.724288p-1f, 0x1.702e06p-1f, 0x1.6e1f76p-1f,                        /*  48 */
  0x1.6c16c2p-1f, 0x1.6a13cep-1f, 0x1.681682p-1f, 0x1.661ec6p-1f,                        /*  52 */
  0x1.642c86p-1f, 0x1.623fa8p-1f, 0x1.605816p-1f, 0x1.5e75bcp-1f,                        /*  56 */
  0x1.5c9882p-1f, 0x1.5ac056p-1f, 0x1.58ed24p-1f, 0x1.571ed4p-1f,                        /*  60 */
  0x1.555556p-1f, 0x1.539094p-1f, 0x1.51d07ep-1f, 0x1.501502p-1f,                        /*  64 */
  0x1.4e5e0ap-1f, 0x1.4cab88p-1f, 0x1.4afd6ap-1f, 0x1.49539ep-1f,                        /*  68 */
  0x1.47ae14p-1f, 0x1.460cbcp-1f, 0x1.446f86p-1f, 0x1.42d662p-1f,                        /*  72 */
  0x1.414142p-1f, 0x1.3fb014p-1f, 0x1.3e22ccp-1f, 0x1.3c995ap-1f,                        /*  76 */
  0x1.3b13b2p-1f, 0x1.3991c2p-1f, 0x1.381382p-1f, 0x1.3698ep-1f,                         /*  80 */
  0x1.3521dp-1f, 0x1.33ae46p-1f, 0x1.323e34p-1f, 0x1.30d19p-1f,                          /*  84 */
  0x1.2f684cp-1f, 0x1.2e025cp-1f, 0x1.2c9fb4p-1f, 0x1.2b404ap-1f,                        /*  88 */
  0x1.29e412p-1f, 0x1.288b02p-1f, 0x1.27350cp-1f, 0x1.25e228p-1f,                        /*  92 */
  0x1.24924ap-1f, 0x1.234568p-1f, 0x1.21fb78p-1f, 0x1.20b47p-1f,                         /*  96 */
  0x1.1f7048p-1f, 0x1.1e2ef4p-1f, 0x1.1cf06ap-1f, 0x1.1bb4a4p-1f,                        /* 100 */
  0x1.1a7b96p-1f, 0x1.194538p-1f, 0x1.181182p-1f, 0x1.16e068p-1f,                        /* 104 */
  0x1.15b1e6p-1f, 0x1.1485fp-1f, 0x1.135c82p-1f, 0x1.12358ep-1f,                         /* 108 */
  0x1.111112p-1f, 0x1.0fef02p-1f, 0x1.0ecf56p-1f, 0x1.0db20ap-1f,                        /* 112 */
  0x1.0c9714p-1f, 0x1.0b7e6ep-1f, 0x1.0a681p-1f, 0x1.0953f4p-1f,                         /* 116 */
  0x1.08421p-1f, 0x1.07326p-1f, 0x1.0624dep-1f, 0x1.05198p-1f,                           /* 120 */
  0x1.041042p-1f, 0x1.03091cp-1f, 0x1.020408p-1f, 0x1.010102p-1f,                        /* 124 */
};

/* 1/F, low word: (float)(__log_oneByF[FIndex] - high word);  */
const float rlibm_logf_oneByF_lo[128] = {
  0x0p+0f, 0x1.fc07fp-29f, -0x1.f81f8p-31f, -0x1.b5bd9p-29f,                             /*   0 */
  -0x1.f07c2p-26f, -0x1.9fc268p-26f, 0x1.7e16ecp-26f, 0x1.203caep-26f,                   /*   4 */
  -0x1.e1e1e2p-29f, 0x1.fc4344p-28f, -0x1.28cfc4p-26f, -0x1.68fa7ap-26f,                 /*   8 */
  -0x1.5f15f2p-28f, 0x1.edd80ep-26f, 0x1.207362p-26f, 0x1.57b864p-27f,                   /*  12 */
  -0x1.c71c72p-28f, 0x1.c3f8fp-29f, 0x1.c0e07p-28f, 0x1.3280dep-26f,                     /*  16 */
  -0x1.67c8a6p-26f, -0x1.12e63ap-28f, -0x1.62fc96p-26f, 0x1.b20364p-31f,                 /*  20 */
  -0x1.af286cp-28f, -0x1.4ea3fap-27f, 0x1.a98ef8p-31f, 0x1.b4069cp-27f,                  /*  24 */
  -0x1.6f96fap-27f, -0x1.a16d4p-27f, -0x1.5df984p-26f, 0x1.dc942p-26f,                   /*  28 */
  -0x1.99999ap-27f, -0x1.fcd1e4p-27f, -0x1.948b1p-28f, 0x1.3a1c46p-26f,                  /*  32 */
  0x1.f3832p-26f, 0x1.a6031ap-26f, 0x1.ed7e76p-26f, -0x1.ea89f6p-26f,                    /*  36 */
  -0x1.e79e7ap-27f, -0x1.535048p-27f, -0x1.f9f9fap-27f, -0x1.7f406p-28f,                 /*  40 */
  0x1.7d05f4p-29f, 0x1.1c1d98p-26f, 0x1.78a4c8p-29f, 0x1.0d2a6cp-27f,                    /*  44 */
  -0x1.745d18p-26f, -0x1.724288p-30f, -0x1.fa3f48p-28f, 0x1.6866f8p-26f,                 /*  48 */
  -0x1.27d27ep-26f, -0x1.d591aep-26f, -0x1.2fd2fep-26f, 0x1.4a246p-26f,                  /*  52 */
  -0x1.bd37a8p-27f, -0x1.1fd3b8p-26f, 0x1.605818p-31f, -0x1.cbfa86p-27f,                 /*  56 */
  0x1.72620ap-26f, 0x1.602b58p-26f, -0x1.efd4e2p-26f, -0x1.d7ca64p-28f,                  /*  60 */
  -0x1.555556p-26f, 0x1.1e81fep-26f, 0x1.5c5f02p-26f, -0x1.5fd5fep-26f,                  /*  64 */
  0x1.cbc14ep-27f, 0x1.c96bdcp-27f, 0x1.4afd6cp-31f, 0x1.d96834p-28f,                    /*  68 */
  0x1.eb851ep-27f, 0x1.fd73e6p-27f, 0x1.58b67ep-27f, 0x1.7547e2p-27f,                    /*  72 */
  -0x1.7d7d7ep-26f, -0x1.3fb014p-31f, -0x1.8dab8p-28f, 0x1.1eeafap-27f,                  /*  76 */
  -0x1.89d89ep-26f, 0x1.830fecp-26f, -0x1.8fd8fep-26f, -0x1.843f18p-26f,                 /*  80 */
  -0x1.3521dp-27f, -0x1.2a10d4p-27f, 0x1.456218p-26f, 0x1.30d19p-29f,                    /*  84 */
  -0x1.2f684cp-28f, 0x1.2e025cp-31f, 0x1.b02594p-26f, 0x1.a02568p-26f,                   /*  88 */
  0x1.3c8254p-26f, -0x1.aee9fep-26f, -0x1.dfb632p-27f, -0x1.efeda2p-26f,                 /*  92 */
  -0x1.b6db6ep-26f, -0x1.d950c8p-27f, 0x1.21fb78p-29f, 0x1.8cf81cp-26f,                  /*  96 */
  -0x1.1f7048p-28f, -0x1.3011e4p-27f, 0x1.b45024p-26f, 0x1.1bb4a4p-31f,                  /* 100 */
  0x1.1a7b96p-29f, 0x1.194538p-30f, -0x1.cfdcfep-26f, 0x1.284e7p-26f,                    /* 104 */
  -0x1.15b1e6p-30f, 0x1.c159a8p-26f, -0x1.d946fep-26f, 0x1.d74c0cp-27f,                  /* 108 */
  -0x1.dddddep-26f, -0x1.e021fep-26f, 0x1.7cd392p-26f, 0x1.11e8d2p-26f,                  /* 112 */
  0x1.f79b48p-26f, 0x1.84b3b8p-26f, 0x1.4d0214p-26f, -0x1.bfbdacp-27f,                   /* 116 */
  0x1.08421p-26f, 0x1.48fef8p-26f, -0x1.a1cacp-26f, -0x1.05198p-26f,                     /* 120 */
  -0x1.f7df7ep-26f, -0x1.5c143cp-26f, 0x1.020408p-29f, -0x1.fdfdfep-26f,                 /* 124 */
};

/* log(F), high word: (float)rlibm_lnF[FIndex].  */
const float rlibm_logf_lnF_hi[128] = {
  0x0p+0f, 0x1.fe02a6p-8f, 0x1.fc0a8cp-7f, 0x1.7b91bp-6f,                                /*   0 */
  0x1.f829bp-6f, 0x1.39e87cp-5f, 0x1.77459p-5f, 0x1.b42dd8p-5f,                          /*   4 */
  0x1.f0a30cp-5f, 0x1.16536ep-4f, 0x1.341d7ap-4f, 0x1.51b074p-4f,                        /*   8 */
  0x1.6f0d28p-4f, 0x1.8c345ep-4f, 0x1.a926d4p-4f, 0x1.c5e548p-4f,                        /*  12 */
  0x1.e27076p-4f, 0x1.fec914p-4f, 0x1.0d77e8p-3f, 0x1.1b72aep-3f,                        /*  16 */
  0x1.29553p-3f, 0x1.371fc2p-3f, 0x1.44d2b6p-3f, 0x1.526e5ep-3f,                         /*  20 */
  0x1.5ff308p-3f, 0x1.6d60fep-3f, 0x1.7ab89p-3f, 0x1.87fa06p-3f,                         /*  24 */
  0x1.9525aap-3f, 0x1.a23bc2p-3f, 0x1.af3c94p-3f, 0x1.bc2868p-3f,                        /*  28 */
  0x1.c8ff7cp-3f, 0x1.d5c216p-3f, 0x1.e27076p-3f, 0x1.ef0adcp-3f,                        /*  32 */
  0x1.fb9186p-3f, 0x1.04025ap-2f, 0x1.0a324ep-2f, 0x1.1058cp-2f,                         /*  36 */
  0x1.1675cap-2f, 0x1.1c898cp-2f, 0x1.22942p-2f, 0x1.2895a2p-2f,                         /*  40 */
  0x1.2e8e2cp-2f, 0x1.347ddap-2f, 0x1.3a64c6p-2f, 0x1.404308p-2f,                        /*  44 */
  0x1.4618bcp-2f, 0x1.4be5fap-2f, 0x1.51aad8p-2f, 0x1.576772p-2f,                        /*  48 */
  0x1.5d1bdcp-2f, 0x1.62c83p-2f, 0x1.686c82p-2f, 0x1.6e08eap-2f,                         /*  52 */
  0x1.739d8p-2f, 0x1.792a56p-2f, 0x1.7eaf84p-2f, 0x1.842d1ep-2f,                         /*  56 */
  0x1.89a338p-2f, 0x1.8f11e8p-2f, 0x1.947942p-2f, 0x1.99d958p-2f,                        /*  60 */
  0x1.9f323ep-2f, 0x1.a4840ap-2f, 0x1.a9cecap-2f, 0x1.af1294p-2f,                        /*  64 */
  0x1.b44f78p-2f, 0x1.b9858ap-2f, 0x1.beb4dap-2f, 0x1.c3dd7ap-2f,                        /*  68 */
  0x1.c8ff7cp-2f, 0x1.ce1afp-2f, 0x1.d32fe8p-2f, 0x1.d83e72p-2f,                         /*  72 */
  0x1.dd46ap-2f, 0x1.e24882p-2f, 0x1.e74426p-2f, 0x1.ec399ep-2f,                         /*  76 */
  0x1.f128f6p-2f, 0x1.f6124p-2f, 0x1.faf588p-2f, 0x1.ffd2ep-2f,                          /*  80 */
  0x1.02552ap-1f, 0x1.04bdfap-1f, 0x1.0723e6p-1f, 0x1.0986f4p-1f,                        /*  84 */
  0x1.0be72ep-1f, 0x1.0e4498p-1f, 0x1.109f3ap-1f, 0x1.12f71ap-1f,                        /*  88 */
  0x1.154c3ep-1f, 0x1.179eacp-1f, 0x1.19ee6cp-1f, 0x1.1c3b82p-1f,                        /*  92 */
  0x1.1e85f6p-1f, 0x1.20cdcep-1f, 0x1.23130ep-1f, 0x1.2555bcp-1f,                        /*  96 */
  0x1.2795e2p-1f, 0x1.29d38p-1f, 0x1.2c0e9ep-1f, 0x1.2e4744p-1f,                         /* 100 */
  0x1.307d74p-1f, 0x1.32b134p-1f, 0x1.34e28ap-1f, 0x1.37117cp-1f,                        /* 104 */
  0x1.393e0ep-1f, 0x1.3b6844p-1f, 0x1.3d9026p-1f, 0x1.3fb5b8p-1f,                        /* 108 */
  0x1.41d8fep-1f, 0x1.43f9fep-1f, 0x1.4618bcp-1f, 0x1.48353ep-1f,                        /* 112 */
  0x1.4a4f86p-1f, 0x1.4c679ap-1f, 0x1.4e7d82p-1f, 0x1.50913cp-1f,                        /* 116 */
  0x1.52a2d2p-1f, 0x1.54b246p-1f, 0x1.56bf9ep-1f, 0x1.58cadcp-1f,                        /* 120 */
  0x1.5ad404p-1f, 0x1.5cdb1ep-1f, 0x1.5ee02ap-1f, 0x1.60e33p-1f,                         /* 124 */
};

/* log(F), low word: (float)(rlibm_lnF[FIndex] - high word).  */
const float rlibm_logf_lnF_lo[128] = {
  0x0p+0f, 0x1.620cfp-33f, -0x1.e07f84p-32f, 0x1.f56c46p-32f,                            /*   0 */
  0x1.cf066p-31f, -0x1.8050a8p-31f, -0x1.39a46p-30f, -0x1.dcd1c8p-30f,                   /*   4 */
  0x1.162a6p-37f, 0x1.d46f5cp-29f, -0x1.3c85c6p-29f, -0x1.f3cf82p-33f,                   /*   8 */
  0x1.5cad6ap-29f, -0x1.39cc9cp-29f, -0x1.6d4aa8p-30f, 0x1.eb78e8p-29f,                  /*  12 */
  0x1.c55e5cp-29f, -0x1.c482a8p-29f, -0x1.97b8d4p-30f, -0x1.5a130cp-28f,                 /*  16 */
  -0x1.f802b8p-29f, 0x1.e8f74p-35f, 0x1.996fa4p-28f, 0x1.d0da1cp-30f,                    /*  20 */
  -0x1.eb0d86p-28f, 0x1.c67488p-29f, 0x1.086c84p-30f, 0x1.483244p-29f,                   /*  24 */
  -0x1.85d4a6p-30f, -0x1.d4a9dp-35f, 0x1.d017fep-28f, -0x1.7a4e66p-28f,                  /*  28 */
  0x1.e6a688p-29f, 0x1.69f772p-28f, 0x1.c55e5cp-28f, 0x1.7b8b26p-28f,                    /*  32 */
  0x1.abc7c6p-28f, -0x1.6965f8p-27f, 0x1.39c872p-29f, -0x1.946d4ap-28f,                  /*  36 */
  0x1.7574c2p-27f, 0x1.6999fap-30f, -0x1.0c21a6p-28f, -0x1.842f2cp-27f,                  /*  40 */
  -0x1.47b8b4p-28f, -0x1.59e0acp-28f, -0x1.52d742p-27f, 0x1.a1a9f8p-28f,                 /*  44 */
  0x1.0e2f6p-29f, -0x1.5110ecp-27f, 0x1.cb7e0cp-28f, -0x1.1754b2p-27f,                   /*  48 */
  -0x1.4fec6cp-31f, -0x1.a8c70ep-27f, -0x1.64eb52p-30f, 0x1.45743cp-27f,                 /*  52 */
  -0x1.2886p-27f, -0x1.15c2fp-33f, -0x1.1f541p-28f, -0x1.785d3ap-28f,                    /*  56 */
  0x1.b05096p-28f, 0x1.cd98b2p-28f, -0x1.ef7484p-29f, 0x1.17e08ap-30f,                   /*  60 */
  0x1.97f30ap-27f, -0x1.e3489ep-27f, -0x1.597deep-28f, -0x1.b710f2p-27f,                 /*  64 */
  -0x1.0cdc28p-28f, -0x1.2d9dep-27f, -0x1.2c7242p-29f, 0x1.f36b54p-28f,                  /*  68 */
  0x1.e6a688p-28f, 0x1.70be7ep-27f, -0x1.ff142cp-30f, 0x1.628bdp-28f,                    /*  72 */
  0x1.307128p-28f, -0x1.60e4f6p-28f, 0x1.d68788p-30f, -0x1.b72e68p-27f,                  /*  76 */
  -0x1.43e45p-32f, -0x1.63f5d4p-28f, 0x1.ef1e64p-27f, 0x1.0afe94p-27f,                   /*  80 */
  0x1.69744p-27f, -0x1.2b6c98p-28f, -0x1.f1906p-28f, 0x1.eae6a4p-26f,                    /*  84 */
  0x1.094aap-27f, 0x1.747322p-27f, -0x1.d2b36ap-29f, -0x1.4d8208p-26f,                   /*  88 */
  -0x1.a16542p-26f, -0x1.09d998p-27f, -0x1.7306d2p-26f, -0x1.1d87b8p-30f,                /*  92 */
  -0x1.8fbf3p-29f, -0x1.cdaa92p-26f, -0x1.082818p-26f, 0x1.d31efap-26f,                  /*  96 */
  -0x1.aec9dcp-26f, -0x1.3d4f76p-29f, 0x1.a891d2p-26f, -0x1.237fb4p-26f,                 /* 100 */
  -0x1.961de8p-26f, -0x1.bb78a4p-27f, -0x1.318f16p-28f, -0x1.57170ap-26f,                /* 104 */
  -0x1.953abcp-26f, 0x1.3fff84p-26f, 0x1.4e2aep-26f, 0x1.345bdp-27f,                     /* 108 */
  0x1.08ce56p-26f, 0x1.7ce734p-28f, 0x1.0e2f6p-28f, -0x1.c2aee4p-26f,                    /* 112 */
  -0x1.27e0a2p-28f, 0x1.f99dc8p-26f, -0x1.c9148ap-26f, 0x1.802d0ep-26f,                  /* 116 */
  0x1.96f16ap-27f, 0x1.e66526p-27f, -0x1.49818cp-26f, -0x1.4650cep-26f,                  /* 120 */
  0x1.86b3e6p-26f, -0x1.c9f44ep-28f, 0x1.2482cep-26f, -0x1.770ee4p-26f,                  /* 124 */
};

/* ------------------------------------------------------------------ */
/* 保留版本（batch-01 opt-00 对 m1/m2/m4 判 useless，池 kept 版本仍是
   39015a3 的 f64 内核，这四格与 m8 的 f32 双字内核共用本头文件与本源文件）
   ------------------------------------------------------------------ */
/* The retained pre-opt-00 double tables.  The stage-4 pool keeps the m1/m2/m4
   cells at the 39015a3 revision, whose interior is f64 and which reads the
   source's original double tables directly; the m8 cell keeps the f32
   double-word revision and reads the hi/lo f32 pairs above.  Both families are
   built from this one tree, so both table sets are defined here: the f32 pairs
   first (unchanged offsets for the m8 cell) and the double tables appended
   after them.  Data only -- no code, no macros, no per-LMUL state.  */
/* 1/F, F = 1 + FIndex * 2^-7, from libm/log.h (__log_oneByF, MIT).  */
const double rlibm_logf_oneByF[128] = {
  0x1p+0, 0x1.fc07f01fc07fp-1, 0x1.f81f81f81f82p-1, 0x1.f44659e4a4271p-1,          /*   0 */
  0x1.f07c1f07c1f08p-1, 0x1.ecc07b301eccp-1, 0x1.e9131abf0b767p-1, 0x1.e573ac901e574p-1, /*   4 */
  0x1.e1e1e1e1e1e1ep-1, 0x1.de5d6e3f8868ap-1, 0x1.dae6076b981dbp-1, 0x1.d77b654b82c34p-1, /*   8 */
  0x1.d41d41d41d41dp-1, 0x1.d0cb58f6ec074p-1, 0x1.cd85689039b0bp-1, 0x1.ca4b3055ee191p-1, /*  12 */
  0x1.c71c71c71c71cp-1, 0x1.c3f8f01c3f8fp-1, 0x1.c0e070381c0ep-1, 0x1.bdd2b899406f7p-1, /*  16 */
  0x1.bacf914c1badp-1, 0x1.b7d6c3dda338bp-1, 0x1.b4e81b4e81b4fp-1, 0x1.b2036406c80d9p-1, /*  20 */
  0x1.af286bca1af28p-1, 0x1.ac5701ac5701bp-1, 0x1.a98ef606a63bep-1, 0x1.a6d01a6d01a6dp-1, /*  24 */
  0x1.a41a41a41a41ap-1, 0x1.a16d3f97a4b02p-1, 0x1.9ec8e951033d9p-1, 0x1.9c2d14ee4a102p-1, /*  28 */
  0x1.999999999999ap-1, 0x1.970e4f80cb872p-1, 0x1.948b0fcd6e9ep-1, 0x1.920fb49d0e229p-1, /*  32 */
  0x1.8f9c18f9c18fap-1, 0x1.8d3018d3018d3p-1, 0x1.8acb90f6bf3aap-1, 0x1.886e5f0abb04ap-1, /*  36 */
  0x1.8618618618618p-1, 0x1.83c977ab2beddp-1, 0x1.8181818181818p-1, 0x1.7f405fd017f4p-1, /*  40 */
  0x1.7d05f417d05f4p-1, 0x1.7ad2208e0ecc3p-1, 0x1.78a4c8178a4c8p-1, 0x1.767dce434a9b1p-1, /*  44 */
  0x1.745d1745d1746p-1, 0x1.724287f46debcp-1, 0x1.702e05c0b817p-1, 0x1.6e1f76b4337c7p-1, /*  48 */
  0x1.6c16c16c16c17p-1, 0x1.6a13cd153729p-1, 0x1.6816816816817p-1, 0x1.661ec6a5122f9p-1, /*  52 */
  0x1.642c8590b2164p-1, 0x1.623fa7701624p-1, 0x1.6058160581606p-1, 0x1.5e75bb8d015e7p-1, /*  56 */
  0x1.5c9882b931057p-1, 0x1.5ac056b015acp-1, 0x1.58ed2308158edp-1, 0x1.571ed3c506b3ap-1, /*  60 */
  0x1.5555555555555p-1, 0x1.5390948f40febp-1, 0x1.51d07eae2f815p-1, 0x1.5015015015015p-1, /*  64 */
  0x1.4e5e0a72f0539p-1, 0x1.4cab88725af6ep-1, 0x1.4afd6a052bf5bp-1, 0x1.49539e3b2d067p-1, /*  68 */
  0x1.47ae147ae147bp-1, 0x1.460cbc7f5cf9ap-1, 0x1.446f86562d9fbp-1, 0x1.42d6625d51f87p-1, /*  72 */
  0x1.4141414141414p-1, 0x1.3fb013fb013fbp-1, 0x1.3e22cbce4a902p-1, 0x1.3c995a47babe7p-1, /*  76 */
  0x1.3b13b13b13b14p-1, 0x1.3991c2c187f63p-1, 0x1.3813813813814p-1, 0x1.3698df3de0748p-1, /*  80 */
  0x1.3521cfb2b78c1p-1, 0x1.33ae45b57bcb2p-1, 0x1.323e34a2b10bfp-1, 0x1.30d190130d19p-1, /*  84 */
  0x1.2f684bda12f68p-1, 0x1.2e025c04b8097p-1, 0x1.2c9fb4d812cap-1, 0x1.2b404ad012b4p-1, /*  88 */
  0x1.29e4129e4129ep-1, 0x1.288b01288b013p-1, 0x1.27350b8812735p-1, 0x1.25e22708092f1p-1, /*  92 */
  0x1.2492492492492p-1, 0x1.23456789abcdfp-1, 0x1.21fb78121fb78p-1, 0x1.20b470c67c0d9p-1, /*  96 */
  0x1.1f7047dc11f7p-1, 0x1.1e2ef3b3fb874p-1, 0x1.1cf06ada2811dp-1, 0x1.1bb4a4046ed29p-1, /* 100 */
  0x1.1a7b9611a7b96p-1, 0x1.19453808ca29cp-1, 0x1.1811811811812p-1, 0x1.16e0689427379p-1, /* 104 */
  0x1.15b1e5f75270dp-1, 0x1.1485f0e0acd3bp-1, 0x1.135c81135c811p-1, 0x1.12358e75d3033p-1, /* 108 */
  0x1.1111111111111p-1, 0x1.0fef010fef011p-1, 0x1.0ecf56be69c9p-1, 0x1.0db20a88f4696p-1, /* 112 */
  0x1.0c9714fbcda3bp-1, 0x1.0b7e6ec259dc8p-1, 0x1.0a6810a6810a7p-1, 0x1.0953f39010954p-1, /* 116 */
  0x1.0842108421084p-1, 0x1.073260a47f7c6p-1, 0x1.0624dd2f1a9fcp-1, 0x1.05197f7d73404p-1, /* 120 */
  0x1.041041041041p-1, 0x1.03091b51f5e1ap-1, 0x1.0204081020408p-1, 0x1.010101010101p-1, /* 124 */
};

/* log(F), F = 1 + FIndex * 2^-7, from libm/log.h (rlibm_lnF, MIT).  */
const double rlibm_logf_lnF[128] = {
  0x0p+0, 0x1.fe02a6b106788p-8, 0x1.fc0a8b0fc03e3p-7, 0x1.7b91b07d5b11ap-6,        /*   0 */
  0x1.f829b0e7833p-6, 0x1.39e87b9febd5fp-5, 0x1.77458f632dcfcp-5, 0x1.b42dd711971bep-5, /*   4 */
  0x1.f0a30c01162a6p-5, 0x1.16536eea37aep-4, 0x1.341d7961bd1dp-4, 0x1.51b073f06183fp-4, /*   8 */
  0x1.6f0d28ae56b4bp-4, 0x1.8c345d6319b2p-4, 0x1.a926d3a4ad563p-4, 0x1.c5e548f5bc743p-4, /*  12 */
  0x1.e27076e2af2e5p-4, 0x1.fec9131dbeabap-4, 0x1.0d77e7cd08e59p-3, 0x1.1b72ad52f67ap-3, /*  16 */
  0x1.29552f81ff523p-3, 0x1.371fc201e8f74p-3, 0x1.44d2b6ccb7d1ep-3, 0x1.526e5e3a1b437p-3, /*  20 */
  0x1.5ff3070a793d3p-3, 0x1.6d60fe719d21cp-3, 0x1.7ab890210d909p-3, 0x1.87fa06520c91p-3, /*  24 */
  0x1.9525a9cf456b4p-3, 0x1.a23bc1fe2b563p-3, 0x1.af3c94e80bff2p-3, 0x1.bc286742d8cd6p-3, /*  28 */
  0x1.c8ff7c79a9a21p-3, 0x1.d5c216b4fbb91p-3, 0x1.e27076e2af2e5p-3, 0x1.ef0adcbdc5936p-3, /*  32 */
  0x1.fb9186d5e3e2ap-3, 0x1.0402594b4d04p-2, 0x1.0a324e27390e3p-2, 0x1.1058bf9ae4ad5p-2, /*  36 */
  0x1.1675cababa60ep-2, 0x1.1c898c16999fap-2, 0x1.22941fbcf7965p-2, 0x1.2895a13de86a3p-2, /*  40 */
  0x1.2e8e2bae11d3p-2, 0x1.347dd9a987d54p-2, 0x1.3a64c556945e9p-2, 0x1.404308686a7e3p-2, /*  44 */
  0x1.4618bc21c5ec2p-2, 0x1.4be5f957778ap-2, 0x1.51aad872df82dp-2, 0x1.5767717455a6cp-2, /*  48 */
  0x1.5d1bdbf5809cap-2, 0x1.62c82f2b9c795p-2, 0x1.686c81e9b14aep-2, 0x1.6e08eaa2ba1e3p-2, /*  52 */
  0x1.739d7f6bbd006p-2, 0x1.792a55fdd47a2p-2, 0x1.7eaf83b82afc3p-2, 0x1.842d1da1e8b17p-2, /*  56 */
  0x1.89a3386c1425ap-2, 0x1.8f11e873662c7p-2, 0x1.947941c2116fap-2, 0x1.99d958117e08ap-2, /*  60 */
  0x1.9f323ecbf984bp-2, 0x1.a484090e5bb0ap-2, 0x1.a9cec9a9a0849p-2, 0x1.af1293247786bp-2, /*  64 */
  0x1.b44f77bcc8f62p-2, 0x1.b9858969310fbp-2, 0x1.beb4d9da71b7bp-2, 0x1.c3dd7a7cdad4dp-2, /*  68 */
  0x1.c8ff7c79a9a21p-2, 0x1.ce1af0b85f3ebp-2, 0x1.d32fe7e00ebd5p-2, 0x1.d83e7258a2f3ep-2, /*  72 */
  0x1.dd46a04c1c4ap-2, 0x1.e24881a7c6c26p-2, 0x1.e744261d68787p-2, 0x1.ec399d2468ccp-2, /*  76 */
  0x1.f128f5faf06ecp-2, 0x1.f6123fa7028acp-2, 0x1.faf588f78f31ep-2, 0x1.ffd2e0857f498p-2, /*  80 */
  0x1.02552a5a5d0fep-1, 0x1.04bdf9da926d2p-1, 0x1.0723e5c1cdf4p-1, 0x1.0986f4f57352p-1, /*  84 */
  0x1.0be72e4252a82p-1, 0x1.0e44985d1cc8bp-1, 0x1.109f39e2d4c96p-1, 0x1.12f719593efbcp-1, /*  88 */
  0x1.154c3d2f4d5e9p-1, 0x1.179eabbd899ap-1, 0x1.19ee6b467c96ep-1, 0x1.1c3b81f713c24p-1, /*  92 */
  0x1.1e85f5e7040dp-1, 0x1.20cdcd192ab6dp-1, 0x1.23130d7bebf42p-1, 0x1.2555bce98f7cbp-1, /*  96 */
  0x1.2795e1289b11ap-1, 0x1.29d37fec2b08ap-1, 0x1.2c0e9ed448e8bp-1, 0x1.2e47436e40268p-1, /* 100 */
  0x1.307d7334f10bep-1, 0x1.32b1339121d71p-1, 0x1.34e289d9ce1d3p-1, 0x1.37117b54747b5p-1, /* 104 */
  0x1.393e0d3562a19p-1, 0x1.3b68449fffc22p-1, 0x1.3d9026a7156fap-1, 0x1.3fb5b84d16f42p-1, /* 108 */
  0x1.41d8fe84672aep-1, 0x1.43f9fe2f9ce67p-1, 0x1.4618bc21c5ec2p-1, 0x1.48353d1ea88dfp-1, /* 112 */
  0x1.4a4f85db03ebbp-1, 0x1.4c679afccee39p-1, 0x1.4e7d811b75bbp-1, 0x1.50913cc01686bp-1, /* 116 */
  0x1.52a2d265bc5aap-1, 0x1.54b2467999497p-1, 0x1.56bf9d5b3f399p-1, 0x1.58cadb5cd7989p-1, /* 120 */
  0x1.5ad404c359f2cp-1, 0x1.5cdb1dc6c1764p-1, 0x1.5ee02a9241675p-1, 0x1.60e32f44788d8p-1, /* 124 */
};
