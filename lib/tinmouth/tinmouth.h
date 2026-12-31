/*
  tinmouth.h - a tiny speech synthesizer for games, in the spirit of 1980s
  software speech (SAM and friends), with a more natural default voice. Single header, C89/C99, no allocations,
  no dependencies beyond <math.h> and <string.h>.

  This is an original implementation. It contains no code or data from SAM.
  Formant values come from published phonetics measurements (Peterson &
  Barney 1952 and general acoustic phonetics); the synthesis method is a
  classic cascade formant synthesizer with a smooth glottal pulse (KLGLOTT88
  shape), breath noise, pitch jitter, a nasal pole/zero pair, coarticulation
  and Klatt-style duration rules; the English letter-to-sound rules were
  written for this project.

  LICENSE: CC0 1.0 Universal (public domain dedication). See end of file.

  USAGE
    In exactly one C/C++ file:
        #define TINMOUTH_IMPLEMENTATION
        #include "tinmouth.h"

        static tm_synth synth;              // ~80 KB, keep it static/heap
        tm_init(&synth, 22050, NULL);       // NULL = default voice
        tm_say(&synth, "Hello, player one.");
        float buf[512];
        int n;
        while ((n = tm_generate(&synth, buf, 512)) > 0) {
            // send n mono float samples (-1..1) to your audio output
        }

    Phonemes can be given directly (ARPAbet, stress digit optional):
        tm_say_phonemes(&synth, "HH AH0 L OW1 . W ER1 L D !");
    or inside text, in braces:  tm_say(&synth, "I {K R IY1 S AX0 S} say");

    Text is UTF-8. Numbers ("1,250", "2.5", "22nd", "-5", "$3.50"), the
    signs % & + = @ #, curly quotes, long dashes and accented letters are
    read; capitals with no vowel ("HP", "NPC") are spelled out; Dr., St.,
    Mr., No. and a few more are expanded. A line can be any length up to
    TM_MAX_TEXT characters of phonemes: it is built a few phrases at a time
    while it plays.

    For the old flat robot sound, set intonation = 0, breath = 0, wobble = 0
    (and crush = 6 for extra grit). Start from tm_voice_default() so new
    fields get sensible values.

    Lip sync: while speaking, tm_mouth_open() / tm_mouth_round() give 0..1
    values and tm_phoneme_now() names the current phoneme.

  EMOTIONS
    Set voice.emotion (TM_HAPPY, TM_SAD, TM_ANGRY, TM_AFRAID, TM_SURPRISED,
    TM_DISGUSTED, TM_WHISPER, TM_CALM) and voice.emotion_amount (0..2, default 1),
    or start a line with a tag:  tm_say(&synth, "[angry] Get out!");
    "[sad 0.5] ..." gives half strength. Tags apply to that line only;
    other [bracketed] text is never spoken.

  PRONUNCIATION
    Words are looked up in your own list (tm_set_words), a hand-checked
    list, then a lexicon of 4000 common words taken from the public-domain
    Moby Pronunciator II (Grady Ward). Unlisted words built on a listed one
    ("ruins", "hoped", "skies", "unkind") are said as the base plus the
    ending. Anything else is sounded out by letter-to-sound rules, with
    stress placed by the shape of the word. Define TM_NO_LEXICON before the
    include to leave the lexicon out (~60 KB).

  PHONEMES
    Vowels: AA AE AH AO AW AX AY EH ER EY IH IX IY OW OY UH UW
    Consonants: B CH D DH F G HH JH K L M N NG P R S SH T TH V W Y Z ZH
    Stress: append 0 (unstressed), 1 (primary) or 2 (secondary) to vowels.
    Pauses: , . ? ! ; : _   (? raises pitch at the end, . and ! lower it)
*/
#ifndef TINMOUTH_H
#define TINMOUTH_H

#ifndef TM_MAX_SEGMENTS
#define TM_MAX_SEGMENTS 512      /* sub-phoneme segments built at a time; longer
                                    lines are built a few phrases at a time */
#endif
#ifndef TM_MAX_TEXT
#define TM_MAX_TEXT 16384        /* max phoneme string length of one line
                                    (about 5 minutes of speech) */
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Emotions for tm_voice.emotion */
enum { TM_NEUTRAL, TM_HAPPY, TM_SAD, TM_ANGRY, TM_AFRAID, TM_SURPRISED,
       TM_DISGUSTED, TM_WHISPER, TM_CALM, TM_EMOTIONS };

typedef struct tm_voice {
    float pitch;       /* base pitch in Hz (default 110; try 60..300)      */
    float speed;       /* speaking rate multiplier (default 1)             */
    float mouth;       /* first formant scale (default 1; 0.7..1.4)        */
    float throat;      /* second formant scale (default 1; 0.7..1.4)       */
    float intonation;  /* 0 = flat robot monotone, 1 = normal, 2 = lively  */
    float volume;      /* output gain (default 1)                          */
    int   crush;       /* lo-fi amount 0..10: fewer bits and a lower sample
                          rate (0 = off, 3 = gritty, 6 = retro, 10 = trashed) */
    float breath;      /* breathiness 0..1 (default 0.3; 0 = hard buzz)    */
    float wobble;      /* natural pitch/loudness variation 0..2 (default 1;
                          0 = perfectly steady machine voice)              */
    int   emotion;     /* TM_NEUTRAL (default), TM_HAPPY, TM_SAD, ...      */
    float emotion_amount; /* 0 = none, 1 = full (default), up to 2 = hammy */
    float brightness;  /* -1 dull .. 0 (default) .. 1 bright               */
    float hiss;        /* consonant noise (s, f, h): -1 none .. 0 (default)
                          .. 1 strong                                      */
} tm_voice;

typedef struct tm_mood {     /* the emotion settings in effect (internal) */
    double pitch, range, speed, accent, fall, pause;
    double volume, breath, tense, tremor, jitter, artic, whisper;
} tm_mood;

#define TM_NPARAM 13
typedef struct tm_segment {
    float a[TM_NPARAM], b[TM_NPARAM]; /* parameter targets at start / end  */
    int   start, dur;            /* in samples                             */
    int   ftr, atr;              /* transition widths in samples           */
    unsigned char ph, stress, flags, punct;
} tm_segment;

typedef struct tm_synth {
    tm_voice   voice;
    tm_mood    mood;
    int        sample_rate;
    tm_segment seg[TM_MAX_SEGMENTS];
    int        nseg, total;
    int        keyt[3 * TM_MAX_SEGMENTS + 2];
    float      keyf[3 * TM_MAX_SEGMENTS + 2];
    int        nkey;
    /* playback state */
    int        t, cur, curkey, fresh;
    float      p[TM_NPARAM], f0, phase, jit, shim;
    float      av, af, ah, dav, daf, dah;
    float      ra[6], rb[6], rc[6], ry1[6], ry2[6];
    float      za, zb, zc, zx1, zx2;
    float      tilt, ty, pgain;
    float      fb0, fb2, fa1, fa2, fx1, fx2, fy1, fy2;
    float      vprev, hold, hacc, blp;
    unsigned   rng, jrng;
    float      open, round;
    double     xr;               /* duration factor while building          */
    int        tpos, tlen;       /* next part of text[] to build            */
    int        base, all;        /* samples before this part; whole line    */
    char       text[TM_MAX_TEXT];
} tm_synth;

void        tm_voice_default(tm_voice *v);
void        tm_init(tm_synth *s, int sample_rate, const tm_voice *v);
void        tm_set_voice(tm_synth *s, const tm_voice *v);
/* Queue an utterance (replaces anything playing). Returns 0, or -1 if the
   line was longer than TM_MAX_TEXT phoneme characters and got cut. */
int         tm_say(tm_synth *s, const char *text);
int         tm_say_phonemes(tm_synth *s, const char *phonemes);
/* Write up to n mono samples in -1..1. Returns the number written; fewer
   than n (eventually 0) means the utterance has finished. */
int         tm_generate(tm_synth *s, float *out, int n);
int         tm_length(const tm_synth *s);    /* utterance length, samples */
int         tm_position(const tm_synth *s);  /* samples generated so far  */
int         tm_done(const tm_synth *s);
void        tm_stop(tm_synth *s);
const char *tm_phoneme_now(const tm_synth *s); /* "" during silence      */
float       tm_mouth_open(const tm_synth *s);  /* 0..1 jaw opening        */
float       tm_mouth_round(const tm_synth *s); /* 0..1 lip rounding       */
/* English text to phoneme string. Returns length, or -1 if truncated. */
int         tm_text_to_phonemes(const char *text, char *out, int cap);
/* Your own pronunciations, checked before every built-in list: a 0-ended
   array of "WORD=PH PH ..." strings, e.g. { "MOLOCH=M OW1 L AA0 K", 0 }.
   Stress digits are optional. A respelling in letters works too
   ("SWORD=sored"; "NECROMANCER=nek ro MAN ser" stresses the part in
   capitals). The array is used in place (keep it alive) and is shared by
   all synths; pass 0 to remove it. */
void        tm_set_words(const char *const *list);
/* "angry" -> TM_ANGRY etc. (any case; "scared" = TM_AFRAID), -1 if unknown */
int         tm_emotion_from_name(const char *name);

#ifdef __cplusplus
}
#endif
#endif /* TINMOUTH_H */

/* ======================================================================= */
#ifdef TINMOUTH_IMPLEMENTATION
#ifndef TINMOUTH_IMPLEMENTATION_DONE
#define TINMOUTH_IMPLEMENTATION_DONE
#include <math.h>
#include <string.h>

/* parameter indices */
/* F1..B3 and NZ (nasal zero) move slowly; AV onward move fast.
   PO is a micro-prosody pitch offset (fraction of f0). */
enum { TM_F1, TM_F2, TM_F3, TM_B1, TM_B2, TM_B3, TM_NZ,
       TM_AV, TM_AF, TM_FF, TM_BF, TM_AH, TM_PO, TM_NP };
#define TM_BLOCK 16
/* phoneme types */
enum { TM_VOW = 1, TM_DIP, TM_APX, TM_NAS, TM_FRI, TM_STP, TM_ASP, TM_AFF };
/* phoneme flags */
#define TM_VOICED 1
#define TM_VELAR  2
#define TM_ASPIR  4
/* segment flags */
#define TM_SVOWEL   1
#define TM_SINHERIT 2
#define TM_SPAUSE   4
#define TM_SVELAR   8

/* calibration gains */
#define TM_KV 0.0000018f    /* voicing   */
#define TM_KA 0.001f        /* aspiration*/
#define TM_KF 1.1f          /* frication */
#define TM_KB 0.00075f       /* breath    */
#define TM_KG 90.0f         /* glottal flow scale */
#define TM_KW 0.0005f       /* whisper   */

typedef struct tm__ph {
    char name[3];
    unsigned char type, flags;
    short dur;                 /* ms (stops: closure ms)        */
    short f[3], e[3], bw[3];   /* formants start/end, bandwidth */
    float av, af;              /* voicing / frication amplitude */
    short ff, bf;              /* frication centre / bandwidth  */
    float ah;                  /* aspiration amplitude          */
} tm__ph;

#define V_ 60,90,150
#define A_ 70,100,150
#define N_ 100,300,400
#define Z3 0,0,0
static const tm__ph tm__phon[] = {
 /* name type   flags dur  F1   F2   F3    end F1..F3      bandwidths  av    af    ff    bf  ah */
 {"IY",TM_VOW,1,150,{280,2250,2950},{Z3},{V_},1.0f,0,0,0,0},
 {"IH",TM_VOW,1,110,{400,1950,2550},{Z3},{V_},1.0f,0,0,0,0},
 {"EH",TM_VOW,1,120,{550,1800,2500},{Z3},{V_},1.0f,0,0,0,0},
 {"AE",TM_VOW,1,160,{680,1700,2400},{Z3},{V_},1.0f,0,0,0,0},
 {"AA",TM_VOW,1,160,{730,1100,2450},{Z3},{V_},1.0f,0,0,0,0},
 {"AH",TM_VOW,1,120,{620,1200,2500},{Z3},{V_},1.0f,0,0,0,0},
 {"AO",TM_VOW,1,160,{580, 880,2400},{Z3},{V_},1.0f,0,0,0,0},
 {"UH",TM_VOW,1,110,{450,1050,2250},{Z3},{V_},1.0f,0,0,0,0},
 {"UW",TM_VOW,1,150,{310, 900,2250},{Z3},{V_},1.0f,0,0,0,0},
 {"ER",TM_VOW,1,160,{480,1350,1700},{Z3},{V_},1.0f,0,0,0,0},
 {"AX",TM_VOW,1, 60,{520,1400,2450},{Z3},{V_},0.8f,0,0,0,0},
 {"IX",TM_VOW,1, 60,{420,1800,2500},{Z3},{V_},0.8f,0,0,0,0},
 {"EY",TM_DIP,1,170,{500,1900,2550},{330,2200,2900},{V_},1.0f,0,0,0,0},
 {"AY",TM_DIP,1,190,{720,1150,2450},{400,1950,2600},{V_},1.0f,0,0,0,0},
 {"OY",TM_DIP,1,200,{560, 870,2400},{400,1850,2550},{V_},1.0f,0,0,0,0},
 {"AW",TM_DIP,1,190,{720,1200,2450},{450, 950,2300},{V_},1.0f,0,0,0,0},
 {"OW",TM_DIP,1,170,{540, 950,2400},{360, 820,2300},{V_},1.0f,0,0,0,0},
 {"W", TM_APX,1, 60,{300, 650,2200},{Z3},{A_},0.85f,0,0,0,0},
 {"Y", TM_APX,1, 60,{270,2100,3000},{Z3},{A_},0.85f,0,0,0,0},
 {"R", TM_APX,1, 60,{330,1100,1450},{Z3},{A_},0.85f,0,0,0,0},
 {"L", TM_APX,1, 60,{340,1050,2800},{Z3},{70,100,200},0.85f,0,0,0,0},
 {"M", TM_NAS,1, 70,{270,1000,2200},{Z3},{N_},0.7f,0,0,0,0},
 {"N", TM_NAS,1, 60,{270,1600,2600},{Z3},{N_},0.7f,0,0,0,0},
 {"NG",TM_NAS,3, 80,{270,1900,2600},{Z3},{N_},0.7f,0,0,0,0},
 {"F", TM_FRI,0,100,{300, 900,2200},{Z3},{V_},0.0f,0.18f,4800,4000,0},
 {"V", TM_FRI,1, 60,{300, 900,2200},{Z3},{V_},0.45f,0.10f,4800,4000,0},
 {"TH",TM_FRI,0,100,{300,1500,2600},{Z3},{V_},0.0f,0.14f,5500,4000,0},
 {"DH",TM_FRI,1, 50,{300,1500,2600},{Z3},{V_},0.5f,0.07f,5500,4000,0},
 {"S", TM_FRI,0,110,{300,1700,2600},{Z3},{V_},0.0f,0.50f,5800,1500,0},
 {"Z", TM_FRI,1, 80,{300,1700,2600},{Z3},{V_},0.4f,0.30f,5800,1500,0},
 {"SH",TM_FRI,0,120,{300,1900,2500},{Z3},{V_},0.0f,0.55f,2800,1000,0},
 {"ZH",TM_FRI,1, 80,{300,1900,2500},{Z3},{V_},0.4f,0.30f,2800,1000,0},
 {"HH",TM_ASP,0, 60,{500,1400,2450},{Z3},{V_},0.0f,0,0,0,0.6f},
 {"P", TM_STP,4, 65,{250, 900,2200},{Z3},{V_},0.0f,0.30f,1500,3000,0},
 {"B", TM_STP,1, 50,{250, 900,2200},{Z3},{V_},0.0f,0.18f,1500,3000,0},
 {"T", TM_STP,4, 55,{300,1700,2600},{Z3},{V_},0.0f,0.55f,4500,3000,0},
 {"D", TM_STP,1, 45,{300,1700,2600},{Z3},{V_},0.0f,0.35f,4500,3000,0},
 {"K", TM_STP,6, 65,{300,1900,2400},{Z3},{V_},0.0f,0.50f,0,800,0},
 {"G", TM_STP,3, 50,{300,1900,2400},{Z3},{V_},0.0f,0.30f,0,800,0},
 {"CH",TM_AFF,4, 50,{300,1900,2500},{Z3},{V_},0.0f,0.55f,2800,1000,0},
 {"JH",TM_AFF,1, 45,{300,1900,2500},{Z3},{V_},0.0f,0.30f,2800,1000,0},
 {"",0,0,0,{Z3},{Z3},{Z3},0,0,0,0,0}
};
#undef V_
#undef A_
#undef N_
#undef Z3

/* ---- English letter-to-sound rules ------------------------------------
   Format: "left|match|right=PHONEMES". First matching rule wins.
   Context symbols:  ' ' word edge   '#' one or more vowels
   ':' zero or more consonants       '^' one consonant
   '.' one voiced consonant          '+' E, I or Y
   '@' one of T S R D L Z N J        '%' suffix (E ER ES ED ING ELY ...)   */
static const char *const tm__rules[] = {
 " |A| =AX", " |ARE| =AA R", " |AR|O=AX R", "|AR|#=EH R", "^|AS|#=EY S",
 "|A|WA=AX", "|AW|=AO", " :|ANY|=EH N IY", "|AGAIN|=AX G EH N",
 "#:|AG|E=IH JH", "#:|ALLY|=AX L IY", " |AL|#=AX L", "|AIR|=EH R", "|AI|=EY",
 "|AY|=EY", "|AU|=AO", "#:|AL| =AX L", "#:|ALS| =AX L Z", "|ALK|=AO K",
 "|ALL|=AO L", "|ALT|=AO L T", " :|ABLE|=EY B AX L", "|ABLE|=AX B AX L",
 "|ANG|+=EY N JH", "|ATION|=EY SH AX N", "W|A|T=AA", "|A|^%=EY", "|AR|=AA R",
 "|A|=AE",
 " |BE|^#=B IX", "|BEING|=B IY IH NG", "|BB|=B", "|B|=B",
 " |CH|^=K", "|CH|=CH", "|CI|A=SH", "|CI|O=SH", "|CI|EN=SH", "|CC|+=K S",
 "|CK|=K", " |COM|P=K AX M", " |CON|=K AX N", "|C|+=S", "|C|=K",
 " |DE|^#=D IX", "|DD|=D", "|D|=D",
 " :|E| =IY", "#:|E| =", "#:T|ED| =IH D", "#:D|ED| =IH D", "#:P|ED| =T",
 "#:K|ED| =T", "#:F|ED| =T", "#:S|ED| =T", "#:X|ED| =T", "#:H|ED| =T",
 "#:C|ED| =T", "#:|ED| =D", "#:S|ES| =IH Z", "#:X|ES| =IH Z", "#:H|ES| =IH Z",
 "#:C|ES| =IH Z", "#:G|ES| =IH Z", "#:Z|ES| =IH Z", "#:P|ES| =S", "#:K|ES| =S",
 "#:T|ES| =S", "#:F|ES| =S", "#:|ES| =Z", "#:|EMENT|=M AX N T", "#:|E|LY=",
 "#:|E|NESS=", "#:|E|FUL=", "|EAR|^=ER", "|EAR|=IY R", "|EAD|=EH D",
 "|EAU|=OW", "|EA|=IY", "|EE|=IY", "|EIGH|=EY", "|EI|=EY", "#:|EY| =IY",
 "|EY|=EY", "|EW|=UW", "|EVER|=EH V ER", "|ERR|#=EH R", "|ER|ER=ER", "|ER|ESS=ER", "|ER|#=EH R", "|ER|=ER",
 "|E|^E =IY", "|E|^ES =IY", "|E|=EH",
 "#:|FUL|=F UH L", "|FF|=F", "|F|=F",
 " |GH|=G", "|GH|=", " |GN|=N", "|GN| =N", "|GE|T=G EH", "|GI|V=G IH",
 "|GIR|=G ER", "BE|GIN|=G IH N", "|GU|I=G", " |GUE|S=G EH", "|GG|=G",
 "|GEON|=JH AX N", "|G|+=JH", "|G|=G",
 " |HAV|=HH AE V", "|H|#=HH", "|H|=",
 " |IN|=IH N", " |I| =AY", "|IND| =AY N D", "|IGH|=AY", "|IGN| =AY N",
 "|ILD| =AY L D", "|IER|=IY ER", "|IE| =AY", "|IE|=IY", "|IR|#=AY R",
 "|IR|=ER", "|IZ|%=AY Z", "|ITY| =IH T IY", "|I|^%=AY", "|I|=IH",
 "|J|=JH",
 " |K|N=", "|K|=K",
 "^|LE| =AX L", "|LL|=L", "|L|=L",
 "|MM|=M", "|M|=M",
 "|NG|E =N JH", "|NG|ES =N JH", "|NG|ED =N JH", "|NGEON|=N JH AX N", "|NG|EOUS=N JH",
 "|NG|=NG", "|NK|=NG K", "|NN|=N", "|N|=N",
 " |OF| =AH V", "|OH| =OW", "|OOK|=UH K", "|OOR|=AO R", "|OO|=UW",
 "|OUGH|T=AO", "|OUGH|=AH F", "|OULD|=UH D", "|OUR|=AW ER", "#:|OUS| =AX S", "|OU|=AW",
 "W|OR|=ER", "|OR|=AO R", "|OW| =OW", "|OW|=AW", "|OY|=OY", "|OI|=OY",
 "|OA|=OW", "|OLD|=OW L D", "|O|THER=AH", "|O|^%=OW", " :|O| =OW", "|O|=AA",
 "|PH|=F", "|PP|=P", "|P|=P",
 "|QU|=K W", "|Q|=K",
 " |RE|^#=R IX", "|RH|=R", "|RR|=R", "|R|=R",
 "|SH|=SH", "|SSION|=SH AX N", "|SSURE|=SH ER", "#|SION|=ZH AX N",
 "|SION|=SH AX N", "#|SURE|=ZH ER", "|SURE|=SH ER", "|SCIE|=S AY EH",
 "|SCH|=S K", "|SC|+=S", "#|S|#=Z", ".|S| =Z", "AY|S| =Z", "EY|S| =Z",
 "OY|S| =Z", "OW|S| =Z", "EW|S| =Z", "EE|S| =Z", "|SS|=S", "|S|=S",
 "#|TH|ER=DH", "|TH|=TH", "|TION|=SH AX N", "|TIAL|=SH AX L",
 "|TURE|=CH ER", "|TCH|=CH", "|TT|=T", "|T|=T",
 " |UNI|=Y UW N IH", " |UN|=AH N", " |USE|=Y UW Z", "|UR|=ER",
 "R|U|^#=UW", "R|U|#=UW", "L|U|^#=UW", "J|U|^#=UW", "@|U|^%=UW", "|U|^%=Y UW", "|UE| =UW", "|UY|=AY", "B|U|SH=UH",
 "P|U|SH=UH", "P|U|LL=UH", "F|U|LL=UH", "P|U|T =UH", "|U|=AH",
 "|V|=V",
 "|WH|O=HH", "|WH|=W", "|WR|=R", "|W|=W",
 " |X|=Z", "|X|=K S",
 " |Y|#=Y", " :|Y| =AY", "IF|Y| =AY", "#:|Y| =IY", "|Y|^%=AY", "|Y|#=Y", "|Y|=IH",
 "|ZZ|=Z", "|Z|=Z",
 0
};

/* Words the rules get wrong (plus number words), with stress marks. */
static const char *const tm__dict[] = {
 "A=AX0", "AN=AE0 N", "AND=AE0 N D", "THE=DH AX0", "OF=AH0 V", "TO=T UW0",
 "FOR=F AO0 R", "FROM=F R AH0 M", "OR=AO0 R", "ARE=AA0 R", "IS=IH1 Z",
 "WAS=W AA1 Z", "HAS=HH AE1 Z", "HAVE=HH AE1 V", "HAVING=HH AE1 V IH0 NG",
 "DO=D UW1", "DOES=D AH1 Z", "WHO=HH UW1", "YOU=Y UW1", "YOUR=Y AO1 R",
 "WERE=W ER1", "GIVE=G IH1 V", "LIVE=L IH1 V", "ONE=W AH1 N",
 "ONCE=W AH1 N S", "TWO=T UW1", "FOUR=F AO1 R", "EIGHT=EY1 T",
 "SEVEN=S EH1 V AX0 N", "ELEVEN=IH0 L EH1 V AX0 N", "FOURTEEN=F AO1 R T IY2 N",
 "NINETEEN=N AY1 N T IY2 N", "EIGHTY=EY1 T IY0", "NINETY=N AY1 N T IY0",
 "ZERO=Z IH1 R OW0", "HUNDRED=HH AH1 N D R AX0 D",
 "THOUSAND=TH AW1 Z AX0 N D", "MILLION=M IH1 L Y AX0 N",
 "BILLION=B IH1 L Y AX0 N", "SOME=S AH1 M", "COME=K AH1 M",
 "COMING=K AH1 M IH0 NG", "DONE=D AH1 N", "NONE=N AH1 N", "GONE=G AO1 N",
 "LOVE=L AH1 V", "MOVE=M UW1 V", "ABOVE=AX0 B AH1 V", "THIS=DH IH1 S",
 "THAT=DH AE1 T", "THESE=DH IY1 Z", "THOSE=DH OW1 Z", "THEY=DH EY1",
 "THEM=DH EH1 M", "THEIR=DH EH1 R", "THERE=DH EH1 R", "THEN=DH EH1 N",
 "THAN=DH AE1 N", "THUS=DH AH1 S", "THOUGH=DH OW1", "THROUGH=TH R UW1",
 "ENOUGH=IH0 N AH1 F", "WHAT=W AH1 T", "WANT=W AA1 N T", "WATER=W AO1 T ER0",
 "BUS=B AH1 S", "US=AH1 S", "TWAS=T W AH1 Z", "ITLL=IH1 T AX0 L", "WHATD=W AH1 T AX0 D", "PLUS=P L AH1 S", "YES=Y EH1 S", "HOW=HH AW1",
 "NOW=N AW1", "WOW=W AW1", "OWN=OW1 N", "KNOWN=N OW1 N", "SHOWN=SH OW1 N",
 "GROWN=G R OW1 N", "SAID=S EH1 D", "SAYS=S EH1 Z", "AGAIN=AX0 G EH1 N",
 "ANY=EH1 N IY0", "MANY=M EH1 N IY0", "BEEN=B IH1 N", "BUILD=B IH1 L D",
 "FRIEND=F R EH1 N D", "PEOPLE=P IY1 P AX0 L", "ONLY=OW1 N L IY0",
 "EYE=AY1", "EYES=AY1 Z", "BOTH=B OW1 TH", "MOST=M OW1 S T", "PUT=P UH1 T",
 "SURE=SH UH1 R", "GREAT=G R EY1 T", "BREAK=B R EY1 K", "HEART=HH AA1 R T",
 "HERE=HH IY1 R", "KEY=K IY1", "WOMAN=W UH1 M AX0 N", "WOMEN=W IH1 M IH0 N",
 "IM=AY1 M", "DONT=D OW1 N T", "CANT=K AE1 N T", "WONT=W OW1 N T",
 "OK=OW1 K EY1", "OKAY=OW1 K EY1", "HELLO=HH EH0 L OW1", "OVER=OW1 V ER0",
 "LEVEL=L EH1 V AX0 L", "WAR=W AO1 R", "WARNING=W AO1 R N IH0 NG",
 "COMPUTER=K AX0 M P Y UW1 T ER0", "ROBOT=R OW1 B AA0 T",
 "ABOUT=AX0 B AW1 T", "AGO=AX0 G OW1", "ALONE=AX0 L OW1 N",
 "ALONG=AX0 L AO1 NG", "AROUND=AX0 R AW1 N D", "AWAY=AX0 W EY1",
 "AHEAD=AX0 HH EH1 D", "ATTACK=AX0 T AE1 K", "ALERT=AX0 L ER1 T",
 "ALARM=AX0 L AA1 R M", "ALIVE=AX0 L AY1 V", "AWAKE=AX0 W EY1 K",
 "SOMEONE=S AH1 M W AH0 N", "ANYONE=EH1 N IY0 W AH0 N",
 "EVERYONE=EH1 V R IY0 W AH0 N", "DATA=D EY1 T AX0", "PLAYER=P L EY1 ER0",
 "PLAYERS=P L EY1 ER0 Z", "LOSE=L UW1 Z", "DEATH=D EH1 TH",
 "HEALTH=HH EH1 L TH", "WEAPON=W EH1 P AX0 N", "TREASURE=T R EH1 ZH ER0",
 "WELCOME=W EH1 L K AX0 M", "GOOD=G UH1 D", "BLOOD=B L AH1 D",
 "BYE=B AY1", "GOODBYE=G UH0 D B AY1", "HUMAN=HH Y UW1 M AX0 N",
 "LIVES=L AY1 V Z", "CASTLE=K AE1 S AX0 L", "ISLAND=AY1 L AX0 N D",
 "BEAR=B EH1 R", "WEAR=W EH1 R", "BEAUTIFUL=B Y UW1 T IH0 F UH0 L",
 "MINUS=M AY1 N AX0 S", "POINT=P OY1 N T", "CETERA=S EH1 T ER0 AX0", "NAIVE=N AY0 IY1 V",
 0
};

static const char *const tm__ones[] = {
 "ZERO","ONE","TWO","THREE","FOUR","FIVE","SIX","SEVEN","EIGHT","NINE","TEN",
 "ELEVEN","TWELVE","THIRTEEN","FOURTEEN","FIFTEEN","SIXTEEN","SEVENTEEN",
 "EIGHTEEN","NINETEEN" };
static const char *const tm__tens[] = {
 "","","TWENTY","THIRTY","FORTY","FIFTY","SIXTY","SEVENTY","EIGHTY","NINETY" };

/* ---- small helpers ------------------------------------------------------ */
static int tm__isl(int c) { return c >= 'A' && c <= 'Z'; }
static int tm__isv(int c) { return c=='A'||c=='E'||c=='I'||c=='O'||c=='U'||c=='Y'; }
static int tm__isc(int c) { return tm__isl(c) && !tm__isv(c); }
static int tm__in(int c, const char *set) { return c && strchr(set, c) != 0; }
static int tm__upper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
static float tm__clamp(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

typedef struct tm__out { char *buf; int cap, len, trunc; } tm__out;

static void tm__cat(tm__out *o, const char *s, int n)
{
    int i;
    if (n <= 0) return;
    if (o->len > 0 && o->buf[o->len - 1] != ' ') {
        if (o->len + 1 >= o->cap) { o->trunc = 1; return; }
        o->buf[o->len++] = ' ';
    }
    if (o->len + n >= o->cap) { o->trunc = 1; return; }
    for (i = 0; i < n; i++) o->buf[o->len++] = s[i];
    o->buf[o->len] = 0;
}

/* ---- rule matching ------------------------------------------------------ */
static int tm__rmatch(const char *pat, int plen, const char *t, int n, int j)
{
    static const char *const suf[] = { "EMENT","ENESS","EFUL","ING","ELY","ER","ES","ED","E",0 };
    int k, s, ch;
    for (k = 0; k < plen; k++) {
        ch = j < n ? t[j] : 0;
        switch (pat[k]) {
        case ' ': if (tm__isl(ch)) return 0; break;
        case '#': if (!tm__isv(ch)) return 0; while (j < n && tm__isv(t[j])) j++; break;
        case ':': while (j < n && tm__isc(t[j])) j++; break;
        case '^': if (!tm__isc(ch)) return 0; j++; break;
        case '.': if (!tm__in(ch, "BDGJLMNRVWZ")) return 0; j++; break;
        case '+': if (!tm__in(ch, "EIY")) return 0; j++; break;
        case '@': if (!tm__in(ch, "TSRDLZNJ")) return 0; j++; break;
        case '%':
            for (s = 0; suf[s]; s++) {
                int L = (int)strlen(suf[s]), q = j + L;
                if (q <= n && strncmp(t + j, suf[s], L) == 0) {
                    if (q < n && t[q] == 'S') q++;
                    if (q >= n || !tm__isl(t[q])) { j = q; break; }
                }
            }
            if (!suf[s]) return 0;
            break;
        default: if (ch != pat[k]) return 0; j++;
        }
    }
    return 1;
}

static int tm__lmatch(const char *pat, int plen, const char *t, int j)
{
    int k, ch;
    for (k = plen - 1; k >= 0; k--) {
        ch = j >= 0 ? t[j] : 0;
        switch (pat[k]) {
        case ' ': if (tm__isl(ch)) return 0; break;
        case '#': if (!tm__isv(ch)) return 0; while (j >= 0 && tm__isv(t[j])) j--; break;
        case ':': while (j >= 0 && tm__isc(t[j])) j--; break;
        case '^': if (!tm__isc(ch)) return 0; j--; break;
        case '.': if (!tm__in(ch, "BDGJLMNRVWZ")) return 0; j--; break;
        case '+': if (!tm__in(ch, "EIY")) return 0; j--; break;
        case '@': if (!tm__in(ch, "TSRDLZNJ")) return 0; j--; break;
        case '%': return 0;
        default: if (ch != pat[k]) return 0; j--;
        }
    }
    return 1;
}

static int tm__is_vowel_tok(const char *s, int n)
{
    static const char *const v = "AA AE AH AO AW AX AY EH ER EY IH IX IY OW OY UH UW ";
    int i;
    if (n != 2) return 0;
    for (i = 0; v[i]; i += 3) if (v[i] == s[0] && v[i + 1] == s[1]) return 1;
    return 0;
}

/* Small words that normally carry no accent in a sentence. */
static const char *const tm__func[] = {
 " A AN THE OF TO IN ON AT BY FOR WITH FROM INTO AND OR BUT NOR SO IF AS"
 " THAN THEN IS ARE WAS WERE BE BEEN AM IM I ME MY YOU YOUR HE HIM HIS SHE"
 " HER IT ITS WE US OUR THEY THEM THEIR CAN WILL WOULD SHOULD COULD SHALL"
 " MAY MIGHT MUST DO DOES DID HAS HAVE HAD ", 0 };

#ifndef TM_NO_LEXICON
/* BEGIN LEX */
/* Pronunciation lexicon: 4000 common words Tinmouth gets wrong without it, from
   the public-domain Moby Pronunciator II (Grady Ward) with fixes in tools/moby.js.
   Built by tools/lexicon.js.
   Words sit back to back in sorted order: upper-case letters, then one
   character per phoneme (see tm__lexcodes), with 1/2 after stressed vowels. */
static const char tm__lexcodes[] = "abcdefghijklmnopqrstuvwxyz!#$%&()*+-./:<=";
static const short tm__lexidx[27] = {0,13,19,36,45,54,59,63,68,77,79,80,84,91,94,98,108,109,115,126,132,135,138,142,143,144,145};
static const char *const tm__lex[] = {
 "ABBOTd1+k-ABEDk+c1.ABELm1+kuABERDEENd1+j.a2wABHORRENCEd+)g1tkw$ABHORRENTd+)g1tkw-ABJECTd1+=c/-ABNORMALLYd+wg1tvkuaABOMINABLEk+e1vkwk+kuABORIGINALd2+ktb1=kwkuABRAHAMm1+tk)d2vABREASTk+tc1$-ABROADk+tg1.ABSENCEd1+$kw$ABSENTd1+$kw-ABSOLUTEd1+$kui2-ABSOLUTELYd2+$kui1-uaABSORBEDd+$g1t+.ABSORBINGd+$g1t+bxABSTAINd+$-m1wABSTRACTd1+$-td/-ABSURDd+$j1.ABUSIVEk+si1$bzACCELERATEd/$c1uktm2-ACCEPTd/$c1*-ACCEPTABLEd/$c1*-k+kuACCEPTANCEd/$c1*-kw$ACCESSORYd/$c1$jaACCOMMODATEk/e1vk.m2-",
 "ACCOMMODATIONk/e2vk.m1&kwACCOMPANYk/f1v*kwaACCOMPLISHk/e1v*ub&ACCORDk/g1t.ACCORDANCEk/g1t.kw$ACCOSTEDk/g1$-b.ACCOUNTk/p1w-ACCOUNTANTk/p1w-kw-ACCUMULATIONk/si2vskum1&kwACCURACYd1/sjk$aACCURATEd1/sjb-ACCURSEDk/j1$b.ACCUSEk/si1%ACCUSTOMEDk/f1$-kv.ACHEm1/ACHIEVEk<a1zACKNOWLEDGEd/we1ub=ACKNOWLEDGMENTd/we1ub=vkw-ACQUAINTANCEk/rm1w-kw$ACQUAINTEDk/rm1w-b.ACQUIESCEd2/rac1$ACQUIESCENCEd2/rac1$kw$ACQUIREk/rn1jACQUISITIONd2/rb%b1&kwACQUITk/rb1-ACREm1/jACROSSk/tg1$ACTIVEd1/-bz",
 "ACTIVITYd/-b1zb-aACTUALd1/<ikuACUTEk/si1-ADAMANTd1.kvkw-ADAMANTINEd2.kvd1w-bwADAMITEd1.kvn2-ADDICTIVEk.b1/-bzADDISONd1.b$kwADEQUATEd1.k/rb-ADIEUk.i1ADJACENTk=m1$kw-ADJOININGk=o1wbxADJUSTk=f1$-ADMIRABLEd1.vjk+kuADMIRALd1.vjkuADMIRALTYd1.vjku-aADMIRATIONd2.vktm1&kwADMIREd.vn1jADMISSIONd.vb1&kwADMITd.vb1-ADOk.i1ADORAk.q1tkADORATIONd2.ktm1&kwADVANCEd.zd1w$ADVANTAGEd.zd1w-b=ADVANTAGEOUSd2.zkw-m1=k$ADVENTd1.zcw-ADVENTUREd.zc1w<jADVENTUROUSd.zc1w<jk$ADVERTISEd1.zj-n2%",
 "ADVERTISEMENTd2.zj-n1%vkw-ADVICEd.zn1$ADVISABLEd.zn1%k+kuADVISEd.zn1%ADVOCATEd1.zk/k-AFARkye1tAFEARDkya1t.AFFAIRkyc1tAFFECTkyc1/-AFFECTIONATEkyc1/&kwb-AFFIANCEDkyn1kw$-AFFIDAVITd2yb.m1zb-AFFIRMATIVEkyj1vk-bzAFFORDkyq1t.AFFRIGHTkytn1-AFFRONTkytf1w-AFIELDkya1u.AFIREkyn1jAFLAMEkyum1vAFLOATkyuq1-AFOOTkyh1-AFOREkyq1tAFRAIDkytm1.AFRESHkytc1&AFRICAd1ytb/kAFTERNOONd1y-jwi1wAFTERWARDd1y-jrj.AGATHAd1:k!kAGEDm1=b.AGENCYm1=kw$aAGENTm1=kw-AGGRAVATEd1:tkzm2-AGGREGATEd1:tb:k-AGHASTk:d1$-",
 "AGILEd1=kuAGLOWk:uq1AGOGk:e1:AGONEk:g1wAGREEDk:ta1.AGRICULTUREd1:tk/f2u<jAGROUNDk:tp1w.AGUEm1:siAHe1AHAe)e1AHABm1)d+AHOYk)o1AISLEn1uAJARk=e1tAKINk/b1wALAm1ukALABAMAd2uk+d1vkALAEm1uaALANd1ukwALASkud1$ALBATROSSd1u+k-tg2$ALBEITgu+a1b-ALBINOdu+n1wqALDERSHOTg1u.j&e2-ALEm1uALEXANDERd2ub:%d1w.jALICEd1ub$ALIENm1uskwALLAYkum1ALLEGEDkuc1=.ALLEGIANCEkua1=kw$ALLEGORICALd2uk:g1tb/kuALLEGROkum1:tqALLENd1ukwALLEYd1uaALLIANCEkun1kw$ALLIEDkun1.ALLIESd1un%ALLOWkup1ALLOWABLEkup1k+ku",
 "ALLOWANCEkup1kw$ALLOYd1uoALLUDEkui1.ALLUSIONkui1(kwALLYd1uaALMAd1uvkALMANACg1uvkwd2/ALMIGHTYguvn1-aALMOSTg1uvq$-ALOFTkug1y-ALONGSIDEkug1x$n1.ALOYSIUSd2uqb1&k$ALPHAd1uykALREADYgutc1.aALRIGHTgutn1-ALSOg1u$qALTARg1u-jALTERATIONg2u-ktm1&kwALTERNATEg1u-jwk-ALTERNATELYg1u-jwb-uaALTERNATIVEgu-j1wk-bzALTHOUGHgu#q1ALTITUDEd1u-b-i2.ALTOGETHERg2u-k:c1#jALUMINIUMd2uskvb1wakvALWAYSg1urm%AMATEURd1vk<h2tAMAZEkvm1%AMBERGRISd1v+j:ta2$AMBIGUOUSdv+b1:sik$AMBITIONdv+b1&kwAMBITIOUSdv+b1&k$",
 "AMBUSHd1v+h&AMENm1vc1wAMENDkvc1w.AMERICAkvc1tb/kAMIABLEm1vak+kuAMIDkvb1.AMIDSTkvb1.$-AMISSkvb1$AMMUNITIONd2vskwb1&kwAMONGkvf1xAMONGSTkvf1x$-AMOUNTkvp1w-AMPHIBIANdvyb1+akwAMPHIBIOUSdvyb1+ak$AMSTERDAMd1v$-j.d2vAMULETd1vskub-AMUSEkvsi1%AMYm1vaANALYSISkwd1ub$b$ANCESTRYd1w$c$-taANCHORd1x/jANCHORAGEd1x/jb=ANCIENTm1w&kw-ANDERSON$iue1vANDESd1w.a%ANDIRONd1w.njwANDROMEDAdw.te1vb.kANECDOTEd1wb/.q2-ANEWkwi1ANGERd1x:jANGLEd1x:kuANGRYd1x:taANGUISHd1x:rb&ANGULARd1x:skujANIMALd1wkvku",
 "ANIMATEd1wkvk-ANIMATEDd1wkvm2-b.ANIMOSITYd2wkve1$b-aANNEe1wANNIHILATIONkwn2kum1&kwANNOUNCEkwp1w$ANNOYINGkwo1bxANNUALd1wsikuANONkwe1wANOTHERkwf1#jANSWERd1w$jANTAGONISTdw-d1:kwb$-ANTARCTICdw-e1t/-b/ANTEDILUVIANd2w-a.bui1zakwANTICIPATEdw-b1$k*m2-ANTILLESdw-b1ua%ANTIQUEdw-a1/ANTIQUITYdw-b1/rb-aANXIETYdx%n1b-aANXIOUSd1x/&k$ANYBODYc1wa+e2.aANYMOREc2wavq1tANYWAYc1warm2ANYWHEREc1warc2tAPATHYd1*k!aAPERTUREd1*j<jAPEXm1*c/$APOCRYPHALk*e1/tkykuAPOLOGETICk*e2uk=c1-b/APOPLEXYd1*k*uc2/$a",
 "APOTHECARYk*e1!k/c2taAPPALk*g1uAPPARATUSd2*ktd1-k$APPARELk*d1tkuAPPARENTk*d1tkw-APPEALk*a1uAPPEARk*a1tAPPETITEd1*b-n2-APPLICABLEd1*uk/k+kuAPPLICATIONd2*uk/m1&kwAPPLYk*un1APPRECIATEk*ta1&am2-APPRECIATIVEk*ta1&k-bzAPPREHENDd2*tb)c1w.APPREHENSIONd2*tb)c1w&kwAPPREHENSIVEd2*tb)c1w$bzAPPREHENSIVENESSd2*tb)c1w$bzwc$APPRENTICEk*tc1w-b$APPROPRIATEk*tq1*tam2-APPROVALk*ti1zkuAPPROVEk*ti1zAPRILm1*tkuAPRONm1*tkwARABIANktm1+akwARBITRARYe1t+b-tc2taARBOURe1t+jARCADIAet/m1.ak",
 "ARCHANGELe1t/m2w=kuARCHBISHOPe1t<+b1&k*ARCHIBALDe1t<k+g2u.ARCHITECTe1t/b-c2/-ARCHITECTUREe1t/b-c2/<jAREAc1takARENTe1tw-ARGUEe1t:siARGUMENTe1t:skvkw-ARGUMENTATIVEe2t:skvc1w-k-bzARIDd1ta.ARIGHTktn1-ARISEktn1%ARISENktb1%kwARISTOCRACYd2tb$-e1/tk$aARITHMETICktb1!vk-b2/ARMOURe1tvjAROMATICd2tkvd1-b/ARRANGEktm1w=ARRAYktm1ARRESTktc1$-ARRIVALktn1zkuARRIVEktn1zARROGANCEd1tk:kw$ARROWd1tqARTIFACTe1t-kyd2/-ARTILLERYet-b1ujaARTILLERYMANet-b1ujavkwARTISTICet-b1$-b/ASd%ASCENDENCYk$c1w.kw$a",
 "ASCERTAINd2$j-m1wASHAMEDk&m1v.ASIAm1(kASIATICm2(ad1-b/ASIDEk$n1.ASPECTd1$*c/-ASPIRANTd1$*jkw-ASSIDUOUSLYk$b1=ik$uaASSOCIATEk$q1&am2-ASSOCIATIONk$q2$am1&kwASSURANCEk&h1tkw$ASSUREk&h1tASSUREDLYk&h1tb.uaASTRONOMERk$-te1wkvjASUNDERk$f1w.jASYLUMk$n1ukvATf-ATHIRSTk!j1$-ATHWARTk-rg1t-ATLANTICd-ud1w-b/ATMOSPHEREd1-vk$ya2tATONEk-q1wATOPk-e1*ATROCIOUSk-tq1&k$ATTACHk-d1<ATTAINk-m1wATTEMPTk-c1v*-ATTENDk-c1w.ATTENTIVEk-c1w-bzATTIREk-n1jATTORNEYk-j1waATTRACTk-td1/-ATTRACTIVEk-td1/-bz",
 "ATTRIBUTEd1-tk+si2-AUDACIOUSg.m1&k$AUDIq1.aAUDIENCEg1.akw$AUGMENTg:vc1w-AUGUSTg:f1$-AUNTd1w-AUNTIEd1w-aAUNTYd1w-aAURAg1tkAUSTINg1$-kwAUSTRALIAg$-tm1uskAUSTRALIANg$-tm1uskwAUSTRIANg1$-takwAUTHORITATIVEk!g1tb-m2-bzAUTHORITYk!g1tb-aAUTHORIZEDg1!ktn2%.AUTUMNg1-kvAVAILkzm1uAVARICEd1zjb$AVASTkzd1$-AVENUEd1zkwsi2AVERAGEd1zjb=AVERSEkzj1$AVERSIONkzj1(kwAVERTkzj1-AVOIDkzo1.AVOWEDkzp1.AWAKENkrm1/kwAWESOMEg1$kvAWHILEkrn1uAWKWARDg1/rj.AWOKEkrq1/AWRYktn1AXEd1/$AXIOMd1/$akvAZORESm1%qt%",
 "AZUREd1(j",
 "BABOON+d+i1wBABY+m1+aBACKGAMMON+d1/:d2vkwBACKWARD+d1/rj.BACON+m1/kwBACTERIA+d/-a1takBADE+d1.BADGE+d1=BADINAGE+d2.f1we(BALD+g1u.BALEEN+kua1wBALLAD+d1uk.BALLARAT+d1uktd2-BALLAST+d1uk$-BALLOON+kui1wBALM+e1vBALMORAL+duve1tkuBAMBOO+dv+i1BANANA+kwd1wkBANDITRY+d1w.b-taBANQUET+d1x/rb-BAPTISM+d1*-b%kvBARBARIC+et+d1tb/BARBAROUS+e1t+jk$BARBECUE+e1t+k/si2BARGAIN+e1t:bwBARNARD+e1twj.BAROMETER+kte1vb-jBARON+d1tkwBAROQUE+ktq1/BARQUE+e1t/BARRACKS+d1tk/$BARREL+d1tkuBARREN+d1tkw",
 "BARRICADE+d1tk/m2.BARROW+d1tqBARTHOLOMEW+et!e1ukvsi2BASALT+k$g1u-BASELESS+m1$ub$BASICALLY+m1$b/uaBASKET+d1$/b-BATHE+m1#BATHS+d1#%BATTERY+d1-jaBEADED+a1.b.BEADLE+a1.kuBEARD+a1t.BEAUTIFULLY+si1-kykuaBEAUTY+si1-aBECOME+b/f1vBEDFELLOW+c1.yc2uqBEDFORD+c1.yj.BEDROOM+c1.ti2vBEDSIDE+c1.$n2.BEDSTEAD+c1.$-c2.BEDTIME+c1.-n2vBEFOREHAND+byq1t)d2w.BEFRIEND+bytc1w.BEGGAR+c1:jBEGONE+b:g1wBEHALF+b)d1yBEHAVIOUR+b)m1zsjBELINDA+kub1w.kBELONG+bug1xBELONGINGS+bue1xbx%BELOVED+buf1zb.",
 "BELSHAZZAR+cu&d1%jBENEFACTOR+c1wkyd2/-jBENEFIT+c1wkyb-BENGAL+cw:g1uBENJAMIN+c1w=kvkwBENNET+c1wb-BERKELEY+j1/uaBERKSHIRE+j1/&atBERYL+c1tkuBESET+b$c1-BESIDE+b$n1.BESTOW+b$-q1BETRAY+b-tm1BETWEEN+b-ra1wBETWIXT+b-rb1/$-BEYOND+ae1w.BIBLE+n1+kuBICYCLE+n1$b/kuBIER+a1tBILLIARD+b1usj.BINNACLE+b1wk/kuBIOGRAPHER+ne1:tkyjBIOGRAPHICAL+n2k:td1yb/kuBIOGRAPHY+ne1:tkyaBIOLOGICAL+n2kue1=b/kuBIRDSONG+j1.$exBIRMINGHAM+j1vbxkvBIRTHPLACE+j1!*um2$BISCUIT+b1$/b-BISON+n1$kwBIZARRE+b%e1t",
 "BLACKNESS+ud1/wb$BLANKET+ud1x/b-BLESSED+uc1$b.BLIMEY+un1vaBLINDFOLD+un1w.yq2u.BLOODTHIRSTY+uf1.!j2$-aBLOODY+uf1.aBLOUSE+up1$BLOWN+uq1wBLUISH+ui1b&BOATSWAIN+q1$kwBODILY+e1.kuaBOGLE+q1:kuBOHEMIA+q)a1vakBOHEMIAN+q)a1vakwBOISTEROUS+o1$-jk$BOLT+q1u-BONUS+q1wk$BONY+q1waBOOKCASE+h1/m2$BOREDOM+q1t.kvBORROW+e1tqBOSOM+h1%kvBOSTON+g1$-kwBOTHER+e1#jBOUGH+p1BOUILLABAISSE+i2usk+m1$BOUNDARY+p1w.jaBOUNTIFUL+p1w-kykuBOUQUET+q/m1BOWER+q1jBOWIE+q1aBOWL+q1uBOXER+e1/$jBOYAR+qse1tBOYHOOD+o1)h.",
 "BRAGGART+td1:j-BRASSICA+td1$k/kBRAVERY+tm1zjaBRAZEN+tm1%kwBREAKFAST+tc1/yk$-BREAST+tc1$-BREATH+tc1!BREATHE+ta1#BREATHED+ta1#.BREATHING+ta1#bxBREWERY+ti1jaBRIDAL+tn1.kuBRIDEGROOM+tn1.:ti2vBRIDGE+tb1=BRIDLE+tn1.kuBRILLIANCY+tb1uskw$aBRILLIANT+tb1uskw-BRIMFUL+tb1vyh1uBRIONY+tn1kwaBRITAIN+tb1-kwBROAD+tg1.BROKEN+tq1/kwBROOCH+tq1<BROUGHAM+ti1kvBROW+tp1BRUISE+ti1%BUCCANEER+f2/kwa1tBUDDHISM+h1.b%kvBUDGE+f1=BUFFALO+f1ykuq2BUGLE+si1:kuBUILT+b1u-BUKOVINA+i2/kza1wkBULL+h1uBULLET+h1ub-",
 "BULLY+h1uaBULWARK+h1urj/BUOY+i1aBUOYANCY+o1kw$aBUOYANT+o1kw-BUREAU+sh1tqBURGLAR+j1:ujBURGLARY+j1:ujaBURGUNDY+j1:kw.aBURIAL+c1takuBURY+c1taBUSHIDO+i&a1.qBUSILY+b1%kuaBUSINESS+b1%wb$BUSTLE+f1$kuBUSY+b1%aBUTCHER+h1<jBUTTERFLY+f1-jyun2BUZZARD+f1%j.BYSTANDER+n1$-d2w.j",
 "CACHALOT/d1&kue2-CADIZ/m1.b%CAIRO/c1tqCALABASH/d1uk+d2&CALCULATE/d1u/skum2-CALCULATION/d2u/skum1&kwCALENDAR/d1ukw.jCALF/d1yCALICO/d1uk/q2CALIFORNIA/d2ukyg1twskCALLOUS/d1uk$CALM/e1vCALVES/d1z%CAMERA/d1vjkCAMILLA/kvb1ukCAMPAIGN/dv*m1wCAMPBELL/d1v+kuCANAL/kwd1uCANARY/kwc1taCANDELABRUM/d2w.f1ue+tkvCANDIDATE/d1w.b.k-CANDLELIGHT/d1w.kun2-CANDLESTICK/d1w.ku$-b2/CANDOUR/d1w.jCANINE/m1wnwCANISTER/d1wb$-jCANNA/d1wkCANNAE/d1waCANNOT/d1we-CANOE/kwi1CANVAS/d1wzk$CAPABLE/m1*k+ku",
 "CAPACIOUS/k*m1&k$CAPRICE/k*ta1$CAPTAIN/d1*-kwCAPTIVE/d1*-bzCAPTIVITY/d*-b1zb-aCARAVAN/d1tkzd2wCARBUNCLE/e1t+kx/kuCARCASE/e1t/k$CARCASS/e1t/k$CARESS/ktc1$CARFAX/d1yd/$CARGO/e1t:qCARICATURE/d1tk/k<jCARNIVOROUS/etwb1zjk$CAROLINE/d1tkubwCARPENTER/e1t*kw-jCARPET/e1t*b-CARRIAGE/d1tb=CARRION/d1takwCARROT/d1tk-CARRY/d1taCARTESIAN/et-a1(kwCASCADE/d$/m1.CASHIER/d&a1tCASUAL/d1(ikuCASUALTY/d1(iku-aCATALOGUE/d1-f2ug:CATASTROPHE/k-d1$-tkyaCATERPILLAR/d1-k*b2ujCATHEDRAL/k!a1.tku",
 "CATHERINE/d1!tbwCAUSEWAY/g1%rm2CAUTIONARY/g1&kwc2taCAUTIOUS/g1&k$CEASE$a1$CEDAR$a1.jCEILING$a1ubxCELEBRATE$c1uk+tm2-CELEBRATION$c2uk+tm1&kwCELESTIAL$kuc1$<kuCELLAR$c1ujCENTRAL$cw-te1uCENTRE$c1w-jCENTURY$c1w<jaCEREBRAL$c1tk+tkuCEREMONIAL$c2tkvq1wakuCEREMONIOUS$c2tkvq1wak$CEREMONY$c1tkvq2waCERTAIN$j1-kwCERTAINTY$j1-kw-aCERTIFICATE$j-b1yb/k-CETACEA$a-m1&akCETACEAN$b-m1&kwCETI$a1-nCETOLOGY$a-e1uk=aCETUS$a1-k$CHA<e1CHAGRIN&k:tb1wCHAISE&m1%CHALLENGE<d1ubw=CHAMBER<m1v+j",
 "CHAMBERLAIN<m1v+jubwCHAMPAGNE&dv*m1wCHAN<e1wCHANCERY<d1w$jaCHANNEL<d1wkuCHAOS/m1e$CHAP<e1*CHAPLAIN<d1*ubwCHAPTER<d1*-jCHARACTER/d1tb/-jCHARACTERISTIC/d2tb/-ktb1$-b/CHARIOT<d1tak-CHARITABLE<d1tb-k+kuCHARITY<d1tb-aCHARLATAN&e1tuk-kwCHARLES<e1tu%CHARLOTTE&e1tuk-CHASM/d1%kvCHEETAH<a1-kCHEMICAL/c1vb/kuCHEMISTRY/c1vb$-taCHEQUE<c1/CHERI&c1taCHESHIRE<c1&jCHESTNUT<c1$wf2-CHICHA<a1<kCHIEFTAIN<a1y-kwCHILDISH<n1u.b&CHILE<b1uaCHINA<n1wkCHINESE<nwa1%CHIRON/n1tewCHIVALROUS&b1zkutk$",
 "CHIVALRY&b1zkutaCHOIR/rn1jCHORUS/q1tk$CHOSE&q1%CHOSEN<q1%kwCHOW<p1CHRISTENDOM/tb1$kw.kvCHRISTMAS/tb1$vk$CHRONOLOGICAL/te2wf1ue=b/kuCHURCHYARD<j1<se2t.CIGAR$b:e1tCINCINNATI$b2w$kwd1-aCINQUE$b1x/CIPHER$n1yjCIRCUIT$j1/b-CIRCULAR$j1/skujCIRCULATION$j2/skum1&kwCIRCUMFERENCE$j/f1vyjkw$CIRCUMSPECT$j1/kv$*c2/-CIRCUMSTANCE$j1/kv$-d2w$CITIZENRY$b1-b%kwtaCIVIL$b1zkuCIVILISATION$b2zkub%m1&kwCLAMOROUS/ud1vjk$CLAPHAM/ud1*kvCLARA/uc1tkCLASSES/ud1$a%CLEANLINESS/uc1wuawb$CLEANSE/uc1w%",
 "CLERGYMAN/uj1=avkwCLIENT/un1kw-CLIMATE/un1vb-CLIMAX/un1vd/$CLIMB/un1vCLOTH/ug1!CLOTHES/uq1%CLOTHING/uq1#bxCLUMSY/uf1v%aCOBHAM/e1+kvCOBURG/q1+j:COCAINE/q/m1wCOCKEREL/e1/jkuCOFFEE/g1yaCOFFIN/g1ybwCOGENT/q1=kw-COGNAC/q1wsd/COHEN/q1)mwCOHERENT/q)a1tkw-COINCIDENCE/qb1w$b.kw$COLLAPSE/kud1*$COLLAR/e1ujCOLLATERAL/kud1-jkuCOLLATION/eum1&kwCOLLEAGUE/e1ua:COLLECT/kuc1/-COLLECTIVELY/kuc1/-bzuaCOLLEGE/e1ub=COLLEGIUM/kua1=akvCOLOGNE/kuq1wCOLONEL/j1wkuCOLOR/f1ujCOLOSSAL/kue1$kuCOLOUR/f1uj",
 "COLOURED/f1uk.COLT/q1u-COLUMN/e1ukvCOMB/q1vCOMBAT/e1v+d-COMBINATION/e2v+kwm1&kwCOMBINED/kv+n1w.COMBUSTION/kv+f1$<kwCOMEDIAN/kva1.akwCOMEDY/e1vb.aCOMETH/f1vb!COMFORT/f1vyj-COMFORTABLE/f1vyj-k+kuCOMFY/f1vyaCOMMENT/e1vcw-COMMENTARY/e1vkw-c2taCOMMERCE/e1vj$COMMISSIONAIRE/kvb2&kwc1tCOMMITTEE/kvb1-aCOMMODORE/e1vk.q2tCOMMONER/e1vkwjCOMMONPLACE/e1vkw*um2$COMMOTION/kvq1&kwCOMMUNICATE/kvsi1wk/m2-COMMUNICATION/kvsi2wk/m1&kwCOMMUNICATIVE/kvsi1wk/m2-bzCOMMUNITY/kvsi1wb-aCOMPACT/e1v*d/-",
 "COMPANION/kv*d1wskwCOMPANY/f1v*kwaCOMPARATIVE/kv*d1tk-bzCOMPARISON/kv*d1tb$kwCOMPASS/f1v*k$COMPASSIONATE/kv*d1&kwk-COMPENSATION/e2v*kw$m1&kwCOMPETENT/e1v*b-kw-COMPETITION/e2v*b-b1&kwCOMPLACENCY/kv*um1$kw$aCOMPLAISANCE/kv*um1$kw$COMPLETION/kv*ua1&kwCOMPLEX/e1v*uc/$COMPLEXION/kv*uc1/&kwCOMPLIANCE/kv*un1kw$COMPLICATED/e1v*uk/m2-b.COMPLICATION/e2v*uk/m1&kwCOMPLIMENT/e1v*ukvkw-COMPLIMENTARY/e2v*ukvc1w-jaCOMPLY/kv*un1COMPOSITION/e2v*k%b1&kwCOMPOSURE/kv*q1(jCOMPOUND/e1v*pw.",
 "COMPREHEND/e2v*tb)c1w.COMPREHENSION/e2v*tb)c1w&kwCOMPREHENSIVE/e2v*tb)c1w$bzCOMPRESS/e1v*tc$COMPROMISE/e1v*tkvn2%COMPUNCTION/kv*f1x/&kwCOMPUTATION/e2v*sk-m1&kwCOMRADE/e1vtd.CONCEIT/kw$a1-CONCEIVABLE/kw$a1zk+kuCONCEIVE/kw$a1zCONCENTRATED/e1w$kw-tm2-b.CONCENTRATION/e2w$kw-tm1&kwCONCILIATORY/kw$b1uak-q2taCONCISELY/kw$n1$uaCONCLUSIVE/kw/ui1$bzCONCRETE/e1w/ta-CONDEMN/kw.c1vCONDESCEND/e2w.b$c1w.CONDESCENSION/e2w.b$c1w&kwCONDUCT/e1w.f2/-CONFEDERATE/kwyc1.jk-CONFERENCE/e1wyjkw$",
 "CONFIDANT/e2wyb.d1w-CONFIDENCE/e1wyb.kw$CONFIDENT/e1wyb.kw-CONFIDENTIAL/e2wyb.c1w&kuCONFIGURATION/kwyb2:sktm1&kwCONFINED/kwyn1w.CONFIRMATION/e2wyjvm1&kwCONFLAGRATION/e2wyuk:tm1&kwCONFLICT/e1wyub/-CONFLUENT/e1wyuikw-CONFOUND/ewyp1w.CONFRONT/kwytf1w-CONFUSEDLY/kwysi1%b.uaCONFUSION/kwysi1(kwCONGENIAL/kw=a1wskuCONGRATULATE/kw:td1<kum2-CONGREGATION/e2x:tk:m1&kwCONGREGATIONAL/e2x:tk:m1&kwkuCONGRESS/e1xtc$CONICAL/e1wbkuCONJUNCTION/kw=f1x/&kwCONNECT/kwc1/-CONNECTION/kwc1/&kw",
 "CONNEXION/kwc1/&kwCONNUBIAL/kwi1+akuCONQUER/e1x/jCONQUEST/e1w/rc$-CONSCIENCE/e1w&kw$CONSCIENTIOUS/e2w&ac1w&k$CONSCIOUS/e1w&k$CONSCIOUSNESS/e1w&k$wb$CONSECUTIVE/kw$c1/sk-bzCONSEQUENCE/e1w$k/rc2w$CONSEQUENT/e1w$k/rc2w-CONSERVATIVE/kw$j1zk-bzCONSIDER/kw$b1.jCONSIDERABLE/kw$b1.jk+kuCONSIDERATE/kw$b1.jb-CONSIDERATION/kw$b2.ktm1&kwCONSOLATION/e2w$kum1&kwCONSOLATORY/kw$e1uk-q2taCONSOLE/e1w$quCONSORT/e1w$qt-CONSPICUOUS/kw$*b1/sik$CONSTABLE/e1w$-k+kuCONSTANCY/e1w$-kw$a",
 "CONSTANT/e1w$-kw-CONSTANTINOPLE/e2w$-dw-f1wq*kuCONSTELLATION/e2w$-kum1&kwCONSTERNATION/e2w$-jwm1&kwCONSTIPATION/e2w$-k*m1&kwCONSTITUTION/e2w$-b-i1&kwCONSTITUTIONAL/e2w$-b-i1&kwkuCONSTRUCTIVE/kw$-tf1/-bzCONSUL/e1w$kuCONSULTATION/e2w$ku-m1&kwCONTACT/e1w-d/-CONTAGION/kw-m1=kwCONTEMPLATE/e1w-kv*um2-CONTEMPLATION/e2w-kv*um1&kwCONTEMPLATIVE/kw-c1v*uk-bzCONTEMPORARY/kw-c1v*ktc2taCONTEMPTUOUS/kw-c1v*<ik$CONTEST/e1w-c$-CONTINENT/e1w-kwkw-CONTINENTAL/e2w-f1wcw-kuCONTINGENT/kw-b1w=kw-",
 "CONTINUAL/kw-b1wsikuCONTINUANCE/kw-b1wsikw$CONTINUE/kw-b1wsiCONTINUOUS/kw-b1wsik$CONTINUUM/kw-b1wshkvCONTOUR/e1w-htCONTRACT/e1w-td/-CONTRADICT/e2w-tk.b1/-CONTRADICTION/e2w-tk.b1/&kwCONTRADICTORY/e2w-tk.b1/-jaCONTRARY/e1w-tctaCONTRAST/e1w-td2$-CONTRIVANCE/kw-tn1zkw$CONTROL/kw-tq1uCONVENIENCE/kwza1wskw$CONVENIENT/kwza1wskw-CONVERSATION/e2wzj$m1&kwCONVERSATIONAL/e2wzj$m1&kwkuCONVERSE/e1wzj$CONVERT/e1wzj-CONVEY/kwzm1CONVICT/e1wzb/-CONVIVIAL/kwzb1zakuCONVULSIVE/kwzf1u$bzCOOEE/i1a",
 "COOKERY/h1/jaCOOKIE/h1/aCOOPERATE/qe1*ktm2-COOPERATIVE/qe1*ktm2-bzCOPOLYMER/q*e1ukvjCOPPERPLATE/e1*j*um2-COPYRIGHT/e1*atn2-CORACLE/g1tk/kuCORDIAL/g1t=kuCORDIALITY/gt=d1ub-aCORDUROYS/g1t.kto2%CORONER/g1tkwjCORONET/g1tkwb-CORPOREAL/gt*q1takuCORPS/q1tCORRECT/ktc1/-CORRESPOND/g2tb$*e1w.CORRESPONDENCE/g2tb$*e1w.kw$CORRESPONDENT/g2tb$*e1w.kw-CORRIDOR/g1tb.jCORRUPT/ktf1*-CORRUPTION/ktf1*&kwCORSET/g1t$b-COSMIC/e1%vb/COSMOPOLITAN/e2%vk*e1ub-kwCOSMOS/e1%vk$COST/g1$-COSTUME/e1$-siv",
 "COSY/q1%aCOUGH/g1yCOULDNT/h1.kw-COUNTERBALANCE/p1w-k+d2ukw$COUNTERFEIT/p1w-jyb-COUNTERPART/p1w-j*e2t-COUNTRY/f1w-taCOUPLE/f1*kuCOURAGE/j1b=COURAGEOUS/ktm1=k$COURSE/q1t$COURT/q1t-COURTEOUS/j1-ak$COURTESY/j1-b$aCOURTSHIP/q1t<b*COURTYARD/q1t-se2t.COUSIN/f1%kwCOVEN/f1zkwCOVER/f1zjCOVERAGE/f1zjb=COW/p1COWARD/p1j.COWARDICE/p1j.b$COWHAGE/p1b=COWSHED/p1&c2.COXSWAIN/e1/$kwCRADLE/tm1.kuCRANIUM/tm1wakvCRAVAT/tkzd1-CRAVEN/tm1zkwCRAZY/tm1%aCREATE/tam1-CREATION/tam1&kwCREATIVE/tam1-bz",
 "CREATOR/tam1-jCREDITABLE/tc1.b-k+kuCREDULOUS/tc1=kuk$CRETIN/ta1-kwCRIMSON/tb1v%kwCRISIS/tn1$b$CRITICISM/tb1-b$b2%kvCROCKERY/te1/jaCROESUS/ta1$k$CROOKED/th1/b.CROQUET/tq/m1CROSS/tg1$CROWBAR/tq1+e2tCRUELTY/ti1ku-aCRUISE/ti1%CRUMB/tf1vCRUSADE/ti$m1.CRYSTALLINE/tb1$-kubwCUBIC/si1+b/CUBICAL/si1+b/kuCUCKOO/i1/iCUCUMBER/si1/kv+jCULPA/f1u*kCUMULOUS/si1vskuk$CUPBOARD/f1+j.CUPIDITY/si*b1.b-aCUPOLA/si1*kukCURATE/sh1tb-CURE/sh1tCURFEW/j1ysiCURIOSITY/sh2tae1$b-aCURIOUS/sh1tak$",
 "CURRANT/j1kw-CURRENT/j1kw-CURSED/j1$b.CURTAIN/j1-kwCUSHION/h1&kwCUSSED/f1$b.CUSTOMARILY/f1$-kvc2tkuaCUSTOMARY/f1$-kvc2taCUTLASS/f1-uk$CUTOFF/f1-g2yCUVIER/si1zam2CYCLE$n1/kuCYLINDER$b1ubw.jCYNICISM$b1wb$b2%kvCYPRESS$n1*tk$CZAR%e1tCZARINA%eta1wk",
 "DAEMON.a1vkwDAH.e1DAIMYO.n1vsgDAMN.d1vDAMNATION.dvwm1&kwDANGEROUS.m1w=jk$DANIEL.d1wskuDANISH.m1wb&DANUBE.d1wsi+DARDANELLES.e2t.f1wcu%DARESAY.c1t$m1DARKNESS.e1t/wb$DAVID.m1zb.DAVIS.m1zb$DAVY.m1zaDAWNING.e1wbxDAYBREAK.m1+tm2/DE.c1DEAF.c1yDEAFENING.c1ykwbxDEALINGS.a1ubx$DEALT.c1u-DEBRIS.k+ta1DEBT.c1-DECEASE.b$a1$DECEIVE.b$a1zDECENCY.a1$kw$aDECENT.a1$kw-DECEPTIVE.b$c1*-bzDECISIVE.b$n1$bzDECLARE.b/uc1tDECLINE.b1/un2wDECORATED.c1/ktm2-b.DEDUCTIVE.b.f1/-bzDEFERENCE.c1yjkw$",
 "DEFIANCE.byn1kw$DEFIANT.byn1kw-DEFICIENCY.byb1&kw$aDEFINITE.c1ykwb-DEFUNCT.byf1x/-DEFY.byn1DEGREE.b:ta1DEIL.a1uDEITY.a1b-aDELIBERATE.bub1+ctk-DELIBERATION.bub2+ktm1&kwDELICACY.c1uk/k$aDELICATE.c1uk/b-DELIRIOUS.bua1tak$DELIRIUM.bua1takvDELIVER.bub1zjDELIVERANCE.bub1zjkw$DELIVERY.bub1zjaDELUGE.c1usi=DEMEANOUR.bva1wjDEMETER.bva1-jDEMOCRACY.bve1/tk$aDEMON.a1vkwDEMONIAC.bvq1wad2/DEMONSTRATION.c2vkw$-tm1&kwDENIAL.bwn1kuDENMARK.c1wvet/DENY.bwn1DEPRESSED.b*tc1$-DEPUTATION.c2*sk-m1&kw",
 "DERBYSHIRE.j1+a&a2tDERE.a1tDERELICT.c1tkub/-DERISIVELY.btn1$bzuaDESCENDED.b$c1w.b.DESCRIBE.b$/tn1+DESCRIPTION.b$/tb1*&kwDESIDERATA.b$b2.ktm1-kDESIRABLE.b%n1ktk+kuDESIRE.b%n1jDESIROUS.b%n1ktk$DESOLATE.c1$kuk-DESOLATION.c2$kum1&kwDESPAIR.b$*c1tDESPERADO.c2$*kte1.qDESPERATE.c1$*jb-DESPERATION.c2$*ktm1&kwDESPICABLE.c1$*b/k+kuDESPITE.b$*n1-DESSERT.b%j1-DESTINED.c1$-bw.DESTINY.c1$-kwaDESTITUTE.c1$-b-i2-DESTROY.b$-to1DESTRUCTION.b$-tf1/&kwDESTRUCTIVE.b$-tf1/-bzDETAIL.a1-mu",
 "DETECTIVE.b-c1/-bzDETERMINATE.b-j1vbwk-DETERMINE.b-j1vbwDETESTATION.a2-c$-m1&kwDETOUR.a1-htDETRITUS.b-tn1-k$DEUCE.i1$DEUTERONOMY.i2-kte1wkvaDEVIATE.a1zbm2-DEVIL.c1zkuDEVILISH.c1zkub&DEVIOUS.a1zak$DEVOTED.bzq1-b.DEVOTION.bzq1&kwDEWY.i1aDEXTEROUS.c1/$-tk$DIA.n1kDIADEM.n1k.c2vDIAL.n1kuDIALECT.n1kuc2/-DIALOGUE.n1kug2:DIAMETER.nd1vb-jDIAMOND.n1vkw.DIARRHEA.n2kta1kDIARY.n1jaDICTATORIAL.b2/-k-q1takuDICTIONARY.b1/&kwc2taDIDNT.b1.kw-DIET.n1b-DIFFERENCE.b1yjkw$DIFFERENT.b1yjkw-",
 "DIFFICULT.b1yk/f2u-DIFFICULTY.b1yk/f2u-aDIFFUSE.bysi1$DIGEST.n1=c2$-DIGESTION.b=c1$<kwDIGESTIVE.b=c1$-bzDILEMMA.buc1vkDIMINISH.bvb1wb&DIMINUTION.b2vkwi1&kwDIMINUTIVE.bvb1wsk-bzDINAH.n1wkDIRE.n1jDIRECT.btc1/-DIRECTION.btc1/&kwDIRECTIONAL.btc1/&kwkuDIRECTOR.btc1/-jDISABLED.b$m1+ku.DISADVANTAGE.b2$k.zd1w-b=DISAGREEABLE.b2$k:ta1k+kuDISAPPEAR.b2$k*a1tDISAPPEARANCE.b2$k*a1tkw$DISAPPOINT.b2$k*o1w-DISAPPROBATION.b2$d*tk+m1&kwDISAPPROVAL.b2$k*ti1zkuDISARRAY.b2$ktm1DISCHARGE.b$<e1t=",
 "DISCIPLINE.b1$k*ubwDISCLOSE.b$/uq1%DISCLOSURE.b$/uq1(jDISCOMFITURE.b$/f1vyb<jDISCOMFORT.b$/f1vyj-DISCOMPOSURE.b2$/kv*q1(jDISCONCERTED.b2$/kw$j1-b.DISCONTENT.b2$/kw-c1w-DISCOURAGE.b$/j1b=DISCOURSE.b1$/q2t$DISCOVER.b$/f1zjDISCOVERY.b$/f1zjaDISCREET.b$/ta1-DISHONEST.b$e1wb$-DISHONOUR.b$e1wjDISHONOURABLE.b$e1wjk+kuDISINCLINATION.b$b2w/ukwm1&kwDISINTERESTED.b$b1w-ktc2$-b.DISMAL.b1%vkuDISMAY.b$vm1DISNEY.b1%waDISOBEY.b2$k+m1DISORDER.b$g1t.jDISPIRITED.b$*b1tb-b.DISPLAY.b$*um1",
 "DISPLEASURE.b$*uc1(jDISPOSAL.b$*q1%kuDISQUIET.b$/rn1b-DISREPUTABLE.b$tc1*sk-k+kuDISSATISFIED.b$d1-b$yn2.DISSIMILAR.b$b1vkujDISTANCE.b1$-kw$DISTANT.b1$-kw-DISTINCT.b$-b1x/-DISTINCTION.b$-b1x/&kwDISTINCTIVE.b$-b1x/-bzDISTINGUISH.b$-b1x:rb&DISTRIBUTION.b2$-tk+si1&kwDISTRICT.b1$-tb/-DIVERSE.bzj1$DIVERSION.bzj1(kwDIVERT.bzj1-DIVIDE.bzn1.DIVINE.bzn1wDJINNI=b1waDOCTRINE.e1/-tbwDODGE.e1=DODO.q1.qDOESNT.i1%kw-DOG.g1:DOGGED.g1:b.DOGGERY.g1:jaDOLLAR.e1ujDOMINION.kvb1wskwDONJON.f1w=kw",
 "DORAN.q1tdwDORMITORY.g1tvb-q2taDORMOUSE.g1tvp2$DOSE.q1$DOST.f1$-DOTH.f1!DOUBLE.f1+kuDOUBLET.f1+ub-DOUBLOON.k+ui1wDOUBT.p1-DOUBTLESS.p1-ub$DOUGH.q1DOUGLAS.f1:uk$DOVE.f1zDOWAGER.p1k=jDOWNHEARTED.p1w)e1t-b.DOWNHILL.p1w)b1uDOWNSTAIRS.p1w$-d2j%DOWNSTREAM.p1w$-ta1vDOWNTOWN.p1w-p1wDOWNWARD.p1wrj.DOZEN.f1%kwDRACULA.td1/skukDRAMA.te1vkDRAMATIC.tkvd1-b/DRAUGHT.td1y-DRAUGHTY.td1y-aDRAWER.tg1tDREAMT.tc1v-DRILY.tn1uaDROMEDARY.te1vn.c2taDROUGHT.tp1-DROWSY.tp1%aDRUNKARD.tf1x/j.",
 "DUBIOUS.i1+ak$DUCHESS.f1<b$DULCE.f1u$aDULY.i1uaDUMB.f1vDUNCAN.f1x/kwDUNNO.kwq1DUODECIMO.i2k.c1$kvq2DUPLICATE.i1*uf2/m-DUPLICITY.i*ub1$b-aDURATION.htm1&kwDURING.h1tbxDUTIFULLY.i1-bykuaDUTY.i1-aDWARF.rg1tyDWARFISH.rg1tyb&DYE.n1DYNAMITE.n1wkvn2-DYSPEPSIA.b$*c1*&k",
 "EAGERa1:jEARNESTj1wb$-EARSHOTa1t&e2-EASIERa1%ajEASILYa1%kuaEASTWARDa1$-rj.ECHOc1/qECONOMICALa2/kwe1vb/kuECSTASYc1/$-k$aEDENa1.kwEDGEc1=EDIBLEc1.k+kuEDIFICEc1.kyb$EDITIONb.b1&kwEDUCATEDc1=h/m2-b.EDUCATIONc2=h/m1&kwEDUCATIONALc2=h/m1&kwkuEDWARDc1.rj.EERc1tEFFECTb1yc2/-EFFECTUALbyc1/<ikuEFFEMINACYbyc1vkwk$aEFFICIENTbyb1&kw-EFFORTc1yj-EFFUSIONbysi1(kwEGREGIOUSb:ta1=k$EGRESSa1:tc$EGYPTa1=b*-EGYPTIANb=b1*&kwEHm1EIGHTEENm1-a1wEIGHTEENTHm1-a1w!EIGHTHm1-!EITHERa1#j",
 "EJACULATIONb=d2/skum1&kwELABORATEbud1+ctk-ELASTICITYbud$-b1$b-aELATEDbum1-b.ELECTbuc1/-ELEMENTc1ukvkw-ELEMENTALc2ukvc1w-kuELEMENTARYc2ukvc1w-jaELEVENTHbuc1zkw!ELIASbun1k$ELIGIBLEc1ub=k+kuELIJAHbun1=kELIZAbun1%kELIZABETHbub1%k+k!ELONGATIONbugx:m1&kwELOQUENCEc1uk/rkw$ELOQUENTc1uk/rkw-ELSEWHEREc1u$rc2tELUDEbui1.ELUSIVEbui1$bzEMBANKMENTcv+d1x/vkw-EMBARKcv+e1t/EMBARRASSMENTcv+d1tk$vkw-EMBATTLEDcv+d1-ku.EMBODIMENTcv+e1.avkw-EMBRACEcv+tm1$EMERGEbvj1=EMERGENCYbvj1=kw$a",
 "EMERITUSbvc1tb-k$EMIGRANTc1vk:tkw-EMIRkva1tEMMAc1vkEMMELINEc1vkua2wEMOTIONbvq1&kwEMOTIONALbvq1&kwkuEMPHASISc1vyk$b$EMPIREc1v*njEMPLOYcv*uo1EMPORIUMcv*q1takvENABLEcwm1+kuENCLOSUREcw/uq1(jENCOUNTERcw/p1w-jENCOURAGEcw/j1b=ENDEAVORcw.c1zjENDEAVOURbw.c1zjENDLESSc1w.ub$ENDURABLEcw.h1tk+kuENDURANCEcw.h1tkw$ENDUREcw.h1tENEMYc1wkvaENERGETICc2wj=c1-b/ENERGYc1wj=aENGAGEcw:m1=ENGINEc1w=kwENGINEERc2w=kwa1tENGLANDb1x:ukw.ENGLISHb1x:ub&ENGLISHMANb1x:ub&vkwENGRAVEcw:tm1zENJOYcw=o1",
 "ENLIGHTENcwun1-kwENORMOUSbwg1tvk$ENSLAVEcw$um1zENSUREcw&h1tENTERPRISEc1w-j*tn2%ENTERTAINc2w-j-m1wENTHUSIASMcw!i1%ad2%kvENTHUSIASTICcw!i2%ad1$-b/ENTIREcw-n1jENTRAILSc1w-tmu%ENTRANCEc1w-tkw$ENVELOPEc1wzkuq2*ENVIOUSc1wzak$EPICUREANc2*k/shta1kwEPILOGUEc1*kug2:EPISODEc1*b$q2.EPISTLEb*b1$kuEPITOMEb*b1-kvaEQUALa1/rkuEQUALITYb/re1ub-aEQUATORb/rm1-jEQUATORIALa2/rk-q1takuEQUESTRIANb/rc1$-takwEQUINOCTIALa2/rkwe1/&kuEQUIPb/rb1*ERADICATEDbtd1.k/m2-b.ERECTbtc1/-ERIEa1taERRj1ERRATICbtd1-b/",
 "ERRONEOUStq1wak$ERSKINEj1$/bwESCAPADEc1$/k*m2.ESCAPEc$/m1*ESOTERICc2$k-c1tb/ESPECIALLYc$*c1&kuaESSAYc$m1ESTATEc$-m1-ESTEEMc$-a1vESTELLAc$-c1ukESTIMABLEc1$-kvk+kuESTUARYc1$<ic2taETERNALb-j1wkuETIQUETTEc1-k/b-EUMENIDESsivc1wb.a2%EUROCLYDONshte1/ub.e2wEUROPEsh1tk*EUROPEANsh2tk*a1kwEVANGELISTbzd1w=kub$-EVAPORATEbzd1*ktm2-EVASIONbzm1(kwEVENa1zkwEVENINGa1zwbxEVENTbzc1w-EVENTUALbzc1w<ikuEVERLASTINGc2zjud1$-bxEVERMOREc2zjvq1tEVERYc1ztaEVERYBODYc1zta+e2.aEVERYTHINGc1zta!b2x",
 "EVERYWHEREc1ztarc2tEVILa1zkuEVINCEbzb1w$EVOKEbzq1/EXACTb:%d1/-EXAGGERATEb:%d1=ktm2-EXAGGERATIONb:%d2=ktm1&kwEXALTEDb:%g1u-b.EXAMb:%d1vEXAMINATIONb:%d2vkwm1&kwEXAMINEb:%d1vbwEXAMPLEb:%d1v*kuEXASPERATEb:%d1$*ktm2-EXCEEDb/$a1.EXCELb/$c1uEXCELLENCEc1/$kukw$EXCELLENTc1/$kukw-EXCEPTb/$c1*-EXCEPTIONb/$c1*&kwEXCEPTIONALb/$c1*&kwkuEXCESSb/$c1$EXCESSIVEb/$c1$bzEXCITABLEb/$n1-k+kuEXCITEb/$n1-EXCLUSIVEb/$/ui1$bzEXCRETEb/$/ta1-EXCUSEb/$/si1$EXECUTEc1/$k/si2-EXECUTIONc2/$k/si1&kw",
 "EXERCISEc1/$j$n2%EXERTb:%j1-EXERTIONb:%j1&kwEXETERc1/$b-jEXHALEc/$)m1uEXHAUSTIONb:%g1$<kwEXHIBITb:%b1+b-EXHIBITIONc2/$k+b1&kwEXILEc1:%nuEXISTb:%b1$-EXISTENCEb:%b1$-kw$EXISTENTb:%b1$-kw-EXITc1:%b-EXODUSc1/$k.k$EXORCIZEc1/$e$n2%EXOTICb:%e1-b/EXPATIATEb/$*m1&am2-EXPECTb/$*c1/-EXPECTATIONc2/$*c/-m1&kwEXPEDITIONc2/$*b.b1&kwEXPENDITUREb/$*c1w.b<jEXPENSEb/$*c1w$EXPENSIVEb/$*c1w$bzEXPERIENCEb/$*a1takw$EXPERIMENTb/$*c1tavkw-EXPERTISEc2/$*j-a1%EXPLAINb/$*um1wEXPLANATORYb/$*ud1wk-q2ta",
 "EXPLETIVEc1/$*uk-bzEXPLODEb/$*uq1.EXPLORATIONc2/$*uktm1&kwEXPLORATORYb/$*uq1tk-q2taEXPLORERb/$*uq1tjEXPLOSIONb/$*uq1(kwEXPOSEDb/$*q1%.EXPOSUREb/$*q1(jEXPRESSb/$*tc1$EXPRESSIONb/$*tc1&kwEXPRESSIVEb/$*tc1$bzEXQUISITEc1/$/rb%b-EXTANTc1/$-kw-EXTENDb/$-c1w.EXTENSIVEb/$-c1w$bzEXTENTb/$-c1w-EXTERIORb/$-a1tajEXTERNALb/$-j1wkuEXTINCTb/$-b1x/-EXTINCTIONb/$-b1x/&kwEXTRAc1/$-tkEXTRAORDINARYb/$-tg1t.f2wctaEXTRAVAGANCEb/$-td1zk:kw$EXTRAVAGANTb/$-td1zk:kw-EXTREMEb/$-ta1vEXTRICATEc1/$-tk/m2-",
 "EXUBERANTb:%i1+jkw-EXULTANTb:%f1u-kw-EXULTATIONc2:%ku-m1&kwEYEBROWn1+tp2EYEDn1.EZEKIELb%a1/aku",
 "FAye1FABULOUSyd1+skuk$FACETIOUSyk$a1&k$FACTORYyd1/-jaFACULTYyd1/ku-aFAHRENHEITyd1tkw)n2-FAILUREym1usjFALSEyg1u$FAMILIARykvb1usjFAMILIARITYykvb2uad1tb-aFAMILYyd1vkuaFAMINEyd1vbwFAMOUSym1vk$FANCIFULyd1w$bykuFANTASTICydw-d1$-b/FANTASYyd1w-k$aFAREWELLyc2trc1uFARTHERye1t#jFARTHESTye1t#b$-FARTHINGye1t#bxFASCINATINGyd1$kwm2-bxFASCINATIONyd2$kwm1&kwFASHIONyd1&kwFASHIONABLEyd1&kwk+kuFASHIONEDyd1$)kw.FASTENyd1$kwFASTIDIOUSyd$-b1.ak$FATALym1-kuFATALITYym-d1ub-aFATHERye1#jFATHOMyd1#kv",
 "FATIGUEyk-a1:FAVORym1zjFAVOURym1zjFAVOURABLEym1zjk+kuFAVOURITEym1zjb-FEATHERyc1#jFEATURELESSya1<jub$FEBRUARYyc1+tic2taFEMALEya1vmuFEMININEyc1vkwbwFERGUSONyj1:k$kwFERMENTyj1vcw-FEROCIOUSyktq1&k$FERRYBOATyc1ta+q2-FERULEyc1tkuFERVOURyj1zjFEUDysi1.FEVERya1zjFEVERISHya1zjb&FEWysi1FEWERysi1jFIDGETYyb1=b-aFIERCEya1t$FIERYyn1ktaFIFTEENyb1y-a1wFIFTIETHyb1y-ab!FIGURATIVELYyb1:sjk-bzuaFIGUREyb1:sjFILIALyb1uakuFINALyn1wkuFINDERyn1w.jFINGERyb1x:jFIREyn1jFISHERYyb1&jaFLAMETHROWERyum1v!tq2j",
 "FLAMINGOyukvb1x:qFLANGEyud1w=FLATTERYyud1-jaFLAVORyum1zjFLAVOURyum1zjFLAYERc1yrf1wFLEXIBLEyuc1/$k+kuFLOODyuf1.FLORAyuq1tkFLOURyup1tFLOURISHyuj1b&FLOWERYyup1jaFLOWNyuq1wFLUIDyui1b.FLURRYyuj1aFOCUSyq1/k$FOEyq1FOLIAGEyq1uab=FOLIOyq1uaq2FOLKyq1/FOOLHARDYyi1u)e2t.aFOOTyh1-FOOTMANyh1-vkwFORBADEyj+d1.FORBEARygt+c1tFORBEARANCEygt+c1tkw$FORBIDyj+b1.FORBIDDENyj+b1.kwFORBOREygt+q1tFOREBODINGyqt+q1.bxFORECASTLEyq1/$kuFOREHEADyg1tb.FOREIGNyg1tbwFORELOCKyq1tue2/FOREMANyq1tvkw",
 "FOREMASTyq1tvd2$-FORENOONyq1twiwFORESEEyqt$a1FORESIGHTyq1t$n2-FORETELLyqt-c1uFOREVERygtc1zjFORFEITyg1tyb-FORGETyj:c1-FORGIVEyj:b1zFORGOTyj:e1-FORGOTTENyj:e1-kwFORLORNygtug1twFORMALyg1tvduFORMIDABLEyg1tvb.k+kuFORMULAyg1tvskukFORSAKENygt$m1/kwFORSOOKygt$h1/FORTHWITHyq2t!rb1!FORTNIGHTyg1t-wb2-FORTUNATEyg1t<kwb-FORTUNEyg1t<kwFORWARDyg1trj.FOSTERyg1$-jFOUNTAINyp1w-kwFOURTHyq1t!FRAGRANTytm1:tkw-FRAMEWORKytm1vrj2/FREDERICKytc1.tb/FREERyta1jFREQUENTyta1/rkw-FRIDAYytn1.aFRIGATEytb1:b-",
 "FRISCOytb1$/qFRITZytb1-$FRONTytf1w-FRONTIERytkw-a1tFRONTISPIECEytf1w-b$*a2$FROSTytg1$-FROSTYytg1$-aFROZENytq1%kwFRUITyti1-FUELysi1kuFUGITIVEysi1=b-bzFULFILLyhuyb1uFUNCTIONyf1x/&kwFUNERALysi1wjkuFUNEREALysiwa1takuFURIOUSysh1tak$FURNITUREyj1wk<jFURTHERyj1#jFURTHESTyj1#b$-FURTIVEyj1-bzFURYysh1taFUTILEysi1-kuFUTUREysi1<j",
 "GALATZ:eud1-$GALLANT:d1ukw-GALLANTRY:d1ukw-taGALLERY:d1ujaGALLEY:d1uaGALLON:d1ukwGALLOP:d1uk*GALLOWS:d1uq%GAMEKEEPER:m1v/a2*jGAOL=m1uGARDENER:e1t.wjGARDENING:e1t.wbxGARDEROBE:e1t.tq2+GARDINER:e1t.wjGARRET:d1tb-GARRICK:d1tb/GARRISON:d1tb$kwGATEWAY:m1-rm2GAUNTLET:g1w-ub-GEAR:a1tGEESE:a1$GELATINOUS=kud1-kwk$GEMS:c1v$GENERAL=c1wjkuGENERATION=c2wktm1&kwGENERATOR=c1wktm2-jGENEROUS=c1wjk$GENIAL=a1wskuGENIUS=a1wsk$GENTEEL=cw-a1uGENTLEMAN=c1w-kuvkwGENUINE=c1wsibw",
 "GEOGRAPHICAL=a2k:td1yb/kuGEOGRAPHY=ae1:tkyaGEOLOGICAL=a2kue1=b/kuGEOMETRY=ae1vb-taGEORGE=g1t=GEORGIANA=g2t=ad1wkGHOST:q1$-GIANT=n1kw-GIDDY:b1.aGIFT:b1y-GIGANTIC=n:d1w-b/GILDED:b1u.b.GILT:b1u-GIMLET:b1vub-GIMME:b1vaGIN:b1wGINGER=b1w=jGIT:b1-GLAMOROUS:ud1vjk$GLAMOUR:ud1vjGLOBULAR:ue1+skujGLORIOUS:uq1tak$GLOVE:uf1zGODLESS:e1.ub$GOGOL:g1:kuGOLDILOCKS:q1u.aue2/$GOLEM:q1ucvGOMORRAH:kvg1tkGONER:g1wjGOODNESS:h1.wc$GOODY:h1.aGOOSE:i1$GORGEOUS:g1t=k$GOSHEN:q1&kwGOVERNESS:f1zjwb$",
 "GOVERNMENT:f1zjwvkw-GOVERNOR:f1zjwjGRACIOUS:tm1&k$GRADUAL:td1=ikuGRADUATE:td1=krk-GRAMMAR:td1vjGRANDEUR:td1w=ctGRANDFATHER:td1wye2#jGRANDMOTHER:td1wvf2#jGRANITE:td1wb-GRAVELY:te1zmuaGRAVESEND:tm2z%c1w.GRAVESTONE:tm1z$-q2wGRAVEYARD:tm1zse2t.GRAVY:tm1zaGREASE:ta1$GREASY:ta1$aGREENWICH:tf1wb<GRIDIRON:tb1.n2jwGRIMY:tn1vaGRINDSTONE:tn1w.$-q2wGRISTLE:tb1$kuGROSS:tq1$GROSVENOR:tq1zwjGROTESQUE:tq-c1$/GROUP:ti1*GROWTH:tq1!GRYPHON:tb1ykwGUARD:e1t.GUARDIANSHIP:e1t.akw&b2*GUERNSEY:j1w%a",
 "GUIDANCE:n1.kw$GUIDED:n1.b.GUNPOWDER:f1w*p2.jGUNWALE:f1wku",
 "HA)e1HABITUAL)k+b1<ikuHABITUES)k+b1<im2%HAE)m1HAGGARD)d1:j.HAH)e1HALF)d1yHALFWAY)d1yrm1HALLO)kuq1HALLOA)kuq1HALLUCINATE)kui1$kwm2-HALLUCINATION)kui2$kwm1&kwHAMMERSMITH)d1vk$vb!HAMPSHIRE)d1v*&atHANDFUL)d1w.yh2uHANDIWORK)d1w.arj2/HANDKERCHIEF)d1x/j<byHANDSOME)d1w$kvHANDWRITING)d1w.tn2-bxHAPPENSTANCE)d1*kw$-d2w$HAPPILY)d1*kuaHAPPINESS)d1*awb$HARASSED)d1tk$-HARBOUR)e1t+jHARDIHOOD)e1t.a)h2.HARMONICA)etve1wk/kHARPOON)et*i1wHARRIS)d1tb$HARROW)d1tqHARRY)d1taHASTE)m1$-HASTEN)m1$kw",
 "HASTY)m1$-aHAVEN)m1zkwHAWAIIAN)krn1kwHAWSER)g1%jHAZARD)d1%j.HAZY)m1%aHEADACHE)c1.m2/HEADSMAN)c1.%vkwHEALTHY)c1u!aHEARKEN)e1t/kwHEARTH)e1t!HEARTILY)e1t-kuaHEARTY)e1t-aHEATHEN)a1#kwHEATHENISH)a1#kwb&HEATHER)c1#jHEAVEN)c1zkwHEAVILY)c1zkuaHEAVY)c1zaHEBREW)a1+tiHED)a1.HEDGE)c1=HEDGEHOG)c1=)e2:HEIGHT)n1-HEINRICH)n1wtb/HEIRc1tHEIRESSc1tb$HELMET)c1uvb-HELMSMAN)c1uv%vkwHELPLESS)c1u*ub$HENCEFORTH)c1w$yq1t!HERCULES)j1/skua2%HEREAFTER)atd1y-jHEREBY)at+n1HEREDITARY)ktc1.b-c2taHEREIN)atb1w",
 "HERETIC)c1tk-b/HEREUPON)a2tk*e1wHERMES)j1va%HERO)a1tqHEROIC)btq1b/HEROS)c1tq$HERSELF)j$c1uyHERTFORDSHIRE)e1tyj.&a2tHES)a1%HI)n1HIDEOUS)b1.ak$HIGHWAYMAN)n1rm2vkwHILARIOUS)buc1tak$HILDESHEIM)b1u.c$)n2vHIMSELF)bv$c1uyHINDER)n1w.jHIS)b%HISPANIOLA)b2$*kwsq1ukHISSELF)b$c1uyHISTORIAN)b$-q1takwHISTORY)b1$-jaHITHERTO)b1#j-i2HOG)g1:HOGSHEAD)g1:%)c2.HOLMES)q1v%HOLT)q1u-HOLY)q1uaHOMEWARD)q1vrj.HOMICIDAL)e2vb$n1.kuHON)f1wHONESTe1wb$-HONESTYe1wb$-aHONEY)f1waHONORe1wjHONORABLEe1wjk+ku",
 "HONOURe1wjHONOURABLEe1wjk+kuHOOD)h1.HOOKAH)h1/kHOOVES)h1z%HOPELESS)q1*ub$HORIZON)ktn1%kwHORIZONTAL)g2tb%e1w-kuHORRIBLE)g1tk+kuHORRID)g1tb.HORRIFY)g1tkyn2HORROR)g1tjHORSEBACK)g1t$+d2/HORSEMAN)g1t$vkwHOSEA)q%a1kHOSPITABLE)e1$*b-k+kuHOST)q1$-HOSTILE)e1$-kuHOTEL)q-c1uHOURp1tHOUSE)p1$HOUSES)p1%b%HOVER)f1zjHOWEVER)pc1zjHUCKLEBERRY)f1/ku+c2taHUE)si1HUGH)si1HULLO)kuq1HUMANE)sivm1wHUMANITY)sivd1wb-aHUMILIATION)sivb2uam1&kwHUMILITY)sivb1ub-aHUMOR)si1vjHUMOROUS)si1vjk$HUMOUR)si1vj",
 "HUNGARIAN)kx:c1takwHUNGER)f1x:jHUNGRY)f1x:taHURRAH)kte1HURRICANE)j1k/m2wHURRY)j1aHUSBAND)f1%+kw.HUSTLE)f1$kuHUZZA)h%e1HYDRAULIC)n.tg1ub/HYENA)na1wkHYMN)b1vHYPNOTISM)b1*wk-b2%kvHYPOTHESIS)n*e1!b$b$",
 "ICEBERGn1$+j:ICEBOXn1$+e2/$ICELANDn1$ukw.ICYn1$aIDEAn.a1kIDEALn.a1kuIDENTICALn.c1w-b/kuIDENTIFYn.c1w-kyn2IDENTITYn.c1w-b-aIDIOTb1.ak-IDIOTICb2.ae1-b/IDLEn1.kuIDOLn1.kuIGNEOUSb1:wak$IGNORANCEb1:wjkw$IGNORANTb1:wjkw-IGNOREb:wq1tILENEnua1wILLINOISb2ukwo1ILLNESSb1uwb$ILLUSTRATEb1uk$-tm2-ILLUSTRATIONb2uk$-tm1&kwILLUSTRIOUSbuf1$-tak$IMAGEb1vb=IMAGINABLEbvd1=kwk+kuIMAGINARYbvd1=kwc2taIMAGINATIONbvd2=kwm1&kwIMAGINATIVEbvd1=kwk-bzIMAGINEbvd1=bwIMBECILEb1v+b$buIMITATEb1vb-m2-",
 "IMMEDIATEbva1.ab-IMMEMORIALb2vkvq1takuIMMINENTb1vkwkw-IMMOVABLEbvi1zk+kuIMPARTIALITYbv*e2t&ad1ub-aIMPATIENCEbv*m1&kw$IMPATIENTbv*m1&kw-IMPENETRABLEbv*c1wb-tk+kuIMPERATIVEbv*c1tk-bzIMPERIALbv*a1takuIMPERIOUSbv*a1tak$IMPETUSb1v*b-k$IMPIOUSb1v*ak$IMPLYbv*un1IMPORTb1v*qt-IMPOSSIBLEbv*e1$k+kuIMPRESSIVEbv*tc1$bzIMPROPERbv*te1*jIMPROPRIETYb2v*tk*tn1b-aIMPROVEbv*ti1zIMPUDENCEb1v*sk.kw$IMPUDENTb1v*sk.kw-IMPULSEb1v*ku$IMPULSIVELYbv*f1u$bzuaIMPUNITYbv*si1wb-aIMPUREbv*sh1t",
 "INACCESSIBLEb2wk/$c1$k+kuINADVERTENTLYb2wk.zj1-kw-uaINARTICULATEb2wet-b1/skub-INASMUCHb2wk%vf1<INBOARDb1w+q2t.INCANDESCENCEb2w/kw.c1$kw$INCANTATIONb2w/dw-m1&kwINCAPABLEbw/m1*k+kuINCARNATEbw/e1twk-INCIDENTb1w$b.kw-INCLINATIONb2w/ukwm1&kwINCLINEDbw/un1w.INCOMEb1w/kvINCOMPLETEb2w/kv*ua1-INCONCEIVABLEb2w/kw$a1zk+kuINCONGRUOUSbw/e1x:tik$INCONSIDERABLEb2w/kw$b1.jk+kuINCONSISTENCYb2w/kw$b1$-kw$aINCONVENIENCEb2w/kwza1wskw$INCONVENIENTb2w/kwza1wskw-INCORPORATEDbw/g1t*ktm2-b.",
 "INCREASEbw/ta1$INCREDIBLEbw/tc1.k+kuINCREDULITYb2w/tb.i1ub-aINCREDULOUSbw/tc1=kuk$INDEBTEDbw.c1-b.INDEFINITEbw.c1ykwb-INDEPENDENTb2w.b*c1w.kw-INDESCRIBABLEb2w.b$/tn1+k+kuINDEXb1w.c/$INDIAb1w.akINDIANb1w.akwINDICATEb1w.k/m2-INDICATIVEbw.b1/k-bzINDIFFERENCEbw.b1yjkw$INDIFFERENTbw.b1yjkw-INDIRECTb2w.ktc1/-INDISCRIMINATELYb2w.b$/tb1vkwb-uaINDISTINCTb2w.b$-b1x/-INDIVIDUALb2w.kzb1=ikuINDIVIDUALITYb2w.kzb2=id1ub-aINDOLENTb1w.kukw-INDUSTRIOUSLYbw.f1$-tak$uaINDUSTRYb1w.k$-ta",
 "INEFFECTUALb2wbyc1/<ikuINESTIMABLEbwc1$-kvk+kuINEVITABLEbwc1zb-k+kuINEXORABLEbwc1/$jk+kuINEXPERIENCEb2wb/$*a1takw$INEXPLICABLEbwc1/$*uk/k+kuINFALLIBLEbwyd1uk+kuINFAMOUSb1wykvk$INFAMYb1wykvaINFANCYb1wykw$aINFANTb1wykw-INFATUATEDbwyd1<im2-b.INFERbwyj1INFERENCEb1wyjkw$INFERIORbwya1tajINFERIORITYbwya2tag1tb-aINFERNALbwyj1wkuINFIDELb1wyb.kuINFINITEb1wykwb-INFLUENCEb1wyuikw$INFLUENTIALb2wyuic1w&kuINFORMATIONb2wyjvm1&kwINGENIOUSbw=a1wsk$INGENUITYb2w=kwi1b-aINHALEbw)m1u",
 "INHERENTbw)a1tkw-INHUMANbw)si1vkwINITIATIVEbwb1&ak-bzINJUNb1w=kwINJUREb1w=jINJURYb1w=jaINJUSTICEbw=f1$-b$INKb1x/INKLINGb1x/ubxINKSTANDb1x/$-d2w.INKYb1x/aINLAIDb1wum2.INLANDb1wukw.INNb1wINNERb1wjINNOCENCEb1wk$kw$INNOCENTb1wk$kw-INNUMERABLEbwi1vjk+kuINQUESTb1w/rc$-INQUIREbw/rn1jINQUIRINGbw/rn1ktbxINQUIRYbw/rn1ktaINSECTb1w$c/-INSEPARABLEbw$c1*jk+kuINSHOREb1w&q1tINSIGHTb1w$n2-INSINUATINGbw$b1wsim2-bxINSOLENCEb1w$kukw$INSOLENTb1w$kukw-INSOMUCHb2w$qvf1<INSPIRATIONb2w$*ktm1&kw",
 "INSPIREbw$*n1jINSTANCEb1w$-kw$INSTANTb1w$-kw-INSTANTANEOUSb2w$-kw-m1wak$INSTINCTbw$-b1x/-INSTINCTIVELYbw$-b1x/-bzuaINSTITUTEb1w$-b-i2-INSTITUTIONb2w$-b-i1&kwINSTRUMENTb1w$-tkvkw-INSUFFERABLEbw$f1yjk+kuINSUFFICIENTb2w$kyb1&kw-INSULARb1w$kujINSULTb1w$ku-INSURANCEbw&h1tkw$INSUREb1w&h1tINTAKEb1w-m2/INTEGUMENTbw-c1:skvkw-INTELLECTb1w-f2uc/-INTELLECTUALb2w-f1uc/<ikuINTELLIGIBLEbw-c1ub=k+kuINTERCHANGEb2w-j<m1w=INTERESTb1w-jb$-INTERFEREb2w-jya1tINTERFERENCEb2w-jya1tkw$",
 "INTERIORbw-a1tajINTERLUDEb1w-jui2.INTERMEDIATEb2w-jva1.am2-INTERMINABLEbw-j1vkwk+kuINTERMITTENTb2w-jvb1-kw-INTERRUPTb2w-ktf1*-INTERVALb1w-jzkuINTIMACYb1w-kvk$aINTIMATEb1w-kvb-INTObw-iINTOLERABLEbw-e1ujk+kuINTONATIONb2w-qwm1&kwINTRICATEb1w-tk/b-INTRODUCEb2w-tk.i1$INVALUABLEbwzd1usik+kuINVARIABLEbwzc1tak+kuINVASIONbwzm1(kwINVENTIVEbwzc1w-bzINVETERATEbwzc1-jb-INVISIBLEbwzb1%k+kuINVITINGbwzn1-bxINVOLUNTARYbwze1ukw-c2taINVULNERABLEbwzf1uwjk+kuINWARDb1wrj.IRENEnta1waIRKSOMEj1/$kv",
 "IRONn1jwIRONCLADntkw/ud1.IRREGULARbtc1:skujIRRELEVANTbtc1ukzkw-IRRESPECTIVEb2tb$*c1/-bzIRRITABLEb1tb-k+kuIRRITATEDb1tb-m2-b.ISHMAELb1&vakuISLEn1uISNTa1%kw-ISOLATEDn1$kum2-b.ISOLATIONn2$kum1&kwISRAELb1%takuISSUEb1&iITALIANb-d1uskwITEMn1-kvITINERANTn-b1wjkw-ITSELFb-$c1uyIVORYn1zjaIZANAGIa1%ewe1:a",
 "JABEZ=m1+b%JACKET=d1/b-JACKKNIFE=d1/wn2yJAGGED=d1:b.JANUARY=d1wsic2taJAPAN=k*d1wJAUNDICED=g1w.b$-JAVA=e1zkJEALOUS=c1uk$JEALOUSY=c1uk$aJEOPARDY=c1*j.aJEROBOAM=c2tk+q1kvJEWELRY=i1kutaJINGLE=b1x:kuJINGO=b1x:qJOE=q1JOINERY=o1wjaJONAH=q1wkJONATHAN=e1wk!kwJOPPA=e1*kJOSEPHsq1%cyJOURNAL=j1wkuJOURNALIST=j1wkub$-JOURNEY=j1waJOURNEYMAN=j1wavkwJUDGE=f1=JUDGMENT=f1=vkw-JUICE=i1$JUICY=i1$aJULIET=i1uak-JULY=iun1JUNCTION=f1x/&kwJUNCTURE=f1x/<jJUNGFRAUsh1xytp2JUNIOR=i1wsjJUPITER=i1*b-j",
 "JURY=h1taJUSTICE=f1$-b$JUVENILE=i1zkwku",
 "KENSINGTON/c1w%bx-kwKEW/si1KEYBOARD/a1+q2t.KEYHOLE/a1)q2uKILN/b1uKINDNESS/n1w.wb$KINDRED/b1w.tb.KNOLLwq1uKNOWLEDGEwe1ub=KUKRI/h1/ta",
 "LAug1LABELum1+kuLABORum1+jLABORATORYud1+tk-q2taLABORIOUSuk+q1tak$LABOURum1+jLABYRINTHud1+jbw!LADENum1.kwLADLEum1.kuLADYum1.aLAMBud1vLAMENTukvc1w-LANDSMANud1w.%vkwLANGUAGEud1x:rb=LANGUIDud1x:rb.LANGUORud1x:jLANYARDud1wsj.LASCARud1$/jLASSIEud1$aLATENTum1-kw-LATERALud1-jkuLATESTum1-b$-LATINud1-kwLATITUDEud1-b-si2.LAUGHud1yLAZARUSud1%jk$LAZYum1%aLEADERua1.jLEAGUEua1:LEANTuc1w-LEAPTuc1*-LEATHERuc1#jLEATHERNuc1#jwLEDGEuc1=LEDGERuc1=ctLEEWARDua1rj.LEGALua1:kuLEGENDARYuc1=kw.c2ta",
 "LEGIONua1=kwLEISUREua1(jLEMMEuc1vaLENGTHuc1x/!LENIENTua1wakw-LEONARDuc1wj.LETHALua1!kuLETHARGYuc1!j=aLETTUCEuc1-b$LEVIua1znLEVIATHANubzn1k!kwLEXICONuc1/$k/e2wLIABLEun1k+kuLIAISEubm1%LIARun1jLIBERALub1+jkuLIBRARIANun+tc1takwLIBRARYun1+tc2taLICENSEun1$kw$LICHENun1/kwLIEUui1LIEUTENANTui-c1wkw-LIFETIMEun1y-n2vLIKELIHOODun1/ua)h2.LIKEWISEun1/rn2%LILLIBULLEROub2ua+kua1tqLIMAua1vkLIMBub1vLIMBERub1v+jLIONun1kwLIQUORub1/jLISTENub1$kwLITERALLYub1-jkuaLITERARYub1-ktc2ta",
 "LITERATUREub1-jk<jLITHEun1#LIVELYun1zuaLIVERub1zjLIVERYub1zjaLIZARDub1%j.LOATHINGuq1#bxLOCALuq1/kuLOCALITYuq/d1ub-aLOCATEuq1/m-LOCATIONuq/m1&kwLOCHue1/LODGEue1=LOFTYug1y-aLOGug1:LOGGERHEADug1:j)c2.LONDONuf1w.kwLONGug1xLONGEuf1w=LONGITUDEue1w=b-i2.LOOPHOLEui1*)q2uLOOSEui1$LORELEIug1tkun2LOSSug1$LOSTug1$-LOUISui1aLOUISAui1a%kLOVERuf1zjLOWLYuq1uaLUCASui1/k$LULLYui1uaLUMINOUSui1vkwk$LUNARui1wjLUNATICui1wk-b/LURIDuh1tb.LUSTREuf1$-jLUXURIOUSuk:(h1tak$LUXURYuf1/&jaLYDIAub1.ak",
 "LYSANDERun$d1w.j",
 "MAve1MABELvm1+kuMACHINEvk&a1wMACHINERYvk&a1wjaMADGEvd1=MADMANvd1.vd2wMADNESSvd1.wb$MAELSTROMvm1u$-tkvMAGIvm1=nMAGICALvd1=b/kuMAGISTRATEvd1=b$-tm2-MAGNANIMOUSvd:wd1wkvk$MAGNETICvd:wc1-b/MAGNIFICENTvd:wb1yb$kw-MAINTAINvmw-m1wMAJESTICvk=c1$-kMAJESTYvd1=b$-aMAJORvm1=jMALADYvd1uk.aMALICEvd1ub$MAMAve1vkMAMMAve1vkMANAve1weMANAGERvd1wb=jMANHOODvd1w)h.MANIAvm1wakMANIACALvkwn1k/kuMANILLAvkwb1ukMANKINDvd2w/n1w.MANTELPIECEvd1w-ku*a2$MANTRAvd1w-tkMANUSCRIPTvd1wsk$/tb2*-MANXvd1x/$",
 "MANXMANvd1x/$vkwMAREve1tmMARIAve1takMARINERvd1tkwjMARITIMEvd1ta-n2vMARKETve1t/b-MARRIAGEvd1tb=MARROWvd1tqMARRYvd1taMARTIANve1t&kwMASONRYvm1$kwtaMASSACREvd1$k/jMASSIVEvd1$bzMASTERMINDve1$-kvn2w.MASTERYvd1$-jaMATERIALvk-a1takuMATERIALIZEvk-a1takun2%MATERNALvk-j1wkuMATEYvm1-aMATRIMONYvd1-tkvq2waMATTHEWvd1!siMATUREvk-sh1jMAULve1uMAYBEvm1+aMAYHAPvm2)d1*MAYNTvm1kw-MEAGREva1:jMEANTvc1w-MEASLESva1%ku%MEASUREvc1(jMECHANICvk/d1wb/MECHANICALvk/d1wb/kuMECHANISMvc1/kwb2%kvMEDICINEvc1.b$kw",
 "MEDITATIVEvc1.b-k-bzMEDITERRANEANvc2.b-ktm1wakwMEDIUMva1.akvMEGALOMANIACvc2:kuqvm1wad2/MELANCHOLYvc1ukw/e2uaMELODIOUSvkuq1.ak$MEMORABLEvc1vjk+kuMEMORANDUMvc2vktd1w.kvMEMORYvc1vjaMENACEvc1wb$MENTORvc1w-qtMEOWvap1MERCENARYvj1$kwc2taMERCHANDISEvj1<kw.n2%MERCIFULvj1$bykuMEREva1tMESSENGERvc1$bw=jMESSINvc1$kwMETALLICvk-d1ub/METAPHORvc1-kyg2tMETEORITEva1-aktn2-METEOROLOGYva2-akte1uk=aMETHINKSvb!b1x/$METICULOUSvk-b1/skuk$MEWSvsi1%MEXICOvc1)a/g2MIAOWvap1MIDDLESEXvb1.ku$c2/$",
 "MIGHTNTvn1-kw-MILITARYvb1ub-c2taMILITIAvbub1&kMINAvn1wkMINCEMEATvb1w$va2-MINDLESSvn1w.ub$MINIATUREvb1wak<jMINIMUMvb1wkvkvMINISTERvb1wb$-jMINORvn1wjMINUTEvb1wb-MIRACLEvb1tk/kuMIRACULOUSvbtd1/shuk$MIRRORvb1tjMISCELLANEOUSvb2$kum1wak$MISCHIEFvb1$<byMISCHIEVOUSvb1$<kzk$MISCREANTvb1$/takw-MISERABLEvb1%jk+kuMISERYvb1%jaMISFORTUNEvb$yg1t<kwMISGUIDEDvb$:n1.b.MISLEADvb$ua1.MISSILEvb1$kuMISSIONARYvb1&kwc2taMISSISvb1$b%MISSISSIPPIvb2$b$b1*aMISSOURIvb%h1aMISSUSvb1$k%MISTAKENvb$-m1/kw",
 "MISTLETOEvb1$ku-q2MISTRESSvb1$-tb$MISUNDERSTANDvb2$kw.j$-d1w.MISUNDERSTOODvb2$kw.j$-h1.MOCKERYve1/jaMODERATEve1.ctk-MODERATIONve2.ktm1&kwMODESTYve1.b$-aMOMENTvq1vkw-MOMENTARILYvq1vkw-c1tkuaMOMENTARYvq1vkw-c2taMOMENTOUSvqvc1w-k$MONDAYvf1w.aMONEYvf1waMONKvf1x/MONKEYvf1x/aMONOMANIAve2wkvm1wakMONOSYLLABLEve1wk$b2uk+kuMONSIEURvk$sj1MONTHvf1w!MORALITYvktd1ub-aMOREOVERvqtq1zjMORONvq1tewMOROSEvktq1$MORRISvg1tk$MORROWvg1tqMORTALvg1t-duMORTARvg1t-jMOSSvg1$MOTHvg1!MOTHERvf1#j",
 "MOTHERLYvf1#kuaMOTIONvq1&kwMOTIONLESSvq1&kwub$MOTIVATIONvq2-kzm1&kwMOTIVEvq1-bzMOTORvq1-jMOTTOve1-qMOULDvq1u.MOULDYvq1u.aMOUNTAINvp1w-kwMOUNTAINOUSvp1w-kwk$MOURNvq1twMOURNFULvq1twyhuMOUSEvp1$MOUSTACHEvk$-e1&MOUTHEDvp1#.MOUTHFULvp1!yh2uMOUTHSvp1#%MRvb1$-jMRSvb1$b%MUvsi1MULTIPLYvf1u-k*un2MULTITUDEvf1u-k-i2.MULTITUDINOUSvf2u-b-si1.bwk$MUNDANEvkw.m1wMURDEROUSvj1.jk$MURRAYvj1aMUSCLEvf1$kuMUSCULARvf1$/skujMUSEUMvsi%a1kvMUSICvsi1%b/MUSICALvsi1%b/kuMUSLINvf1%ubwMUSTARDvf1$-j.",
 "MUSTNTvi1$kw-MUTINEERvsi2-f1watMUTINYvsi1-kwaMUTUALvsi1<ikuMYRIADvb1tak.MYSELFvn$c1uyMYSTERIOUSvb$-a1tak$MYSTERYvb1$-jaMYSTIQUEvb$-a1/",
 "NAKEDwm1/c.NANTUCKETwdw-f1/b-NARRATIVEwd1tk-bzNARROWwd1tqNATwe1-NATIONALwd1&kwkuNATIVEwm1-bzNATURALwd1<jkuNATURALISTwd1<jkub$-NATUREwm1<jNAUGHTwe1-NAUSEAwg1%akNAVALwm1zkuNAVIGATIONwd2zk:m1&kwNAVYwm1zaNEARBYwa1t+n1NECESSARYwc1$b$c2taNECESSITYwb$c1$b-aNECROMANCYwc1/tkvd2w$aNEEDNTwa1.kw-NEERwc1tNEGATIVEwc1:k-bzNEGLECTwb:uc1/-NEGROwa1:tqNEIGHBORINGwm1+ctbxNEIGHBOURwm1+jNEIGHBOURHOODwm1+k)h2.NEITHERwa1#jNEPHEWwc1ysiNEUTRALwi1-tkuNEVERTHELESSwc2zk#kuc1$NEWCASTLEwi1/d2$kuNEWLYwsi1ua",
 "NEWSPAPERwi1%*m2*jNIGHTFALLwn1-yeuNIGHTMAREwn1-vctNINETEENTHwn1w-a1w!NOAHwq1kNOBILITYwq+b1ub-aNOBLEwq1+kuNOBLEMANwq1+kuvkwNOBODYwq1+k.aNOCTURNALwe/-j1wkuNOHOWwq1)pNONwf1wNONCHALANCEwe2w&kue1w$NONESUCHwf2w$f1<NONSENSEwe1w$cw$NOOSEwi1$NORTHERNwq1t#kwNORTHWARDwg1t!rj2.NOTABLEwq1-k+kuNOTARYwq1-jaNOTEPAPERwq1-*m2*jNOTEWORTHYwq1-rj2#aNOTHINGwf1!bxNOTICEwq1-b$NOTICEABLEwq1-b$k+kuNOTIONwq1&kwNOTORIOUSwq-q1tak$NOTWITHSTANDINGwe2-rb#$-d1w.bxNOURISHINGwj1a&bxNOURISHMENTwj1b&vkw-",
 "NOVELTYwe1zku-aNOVEMBERwqzc1v+jNOVICEwe1zb$NOWADAYSwp1k.m2%NOWHEREwq1rc2tNOWTwq1-NOXIOUSwe1/&k$NUMEROUSwi1vjk$NURSERYwj1$ja",
 "OARSMANq1t%vkwOATHSq1#%OBEDIENCEq+a1.akw$OBEDIENTq+a1.akw-OBEISANCEq+m1$kw$OBEYq+m1OBJECTe1+=b/-OBJECTIONABLEk+=c1/&kwk+kuOBLIGATIONe2+uk:f1&kwOBLIQUEk+ua1/OBLIVIONk+ub1zakwOBLIVIOUSk+ub1zak$OBLONGe1+ug2xOBSCUREk+$/sh1tOBSCURITYk+$/sh1tb-aOBSEQUIOUSk+$a1/rak$OBSERVANCEk+%j1zkw$OBSERVANTk+%j1zkw-OBSERVATIONe2+%jzm1&kwOBSERVATORYk+%j1zk-q2taOBSERVEk+%j1zOBSTACLEe1+$-k/kuOBSTINACYe1+$-kwk$aOBSTINATEe1+$-kwb-OBVIOUSe1+zak$OCCASIONk/m1(kwOCCASIONALk/m1(kwkuOCCULTk/f1u-",
 "OCCUPANTe1/sk*kw-OCCUPATIONe2/sk*m1&kwOCCUPYe1/sk*nOCCURk/j1OCCURRENCEk/j1kw$OCEANq1&kwOCTAVOe/-m1zqOCTOBERe/-q1+jODIOUSq1.ak$ODORq1.jODOROUSq1.jk$OFFg1yOFFENCEkyc1w$OFFENDkyc1w.OFFENSEkyc1w$OFFENSIVEkyc1w$bzOFFERg1yjOFFICEg1yb$OFFINGe1ybxOFTENg1ykwOFTTIMESg1y-n2v%OLIVEe1ubzOMENq1vkwOMITqvb1-OMNIPOTENTevwb1*k-kw-ONTOe1w-iOPENq1*kwOPERAq1*jkOPERATIONe2*ktm1&kwOPIATEq1*ak-OPINIONk*b1wskwOPIUMq1*akvOPPORTUNITYe2*j-i1wb-aOPPOSEk*q1%OPPOSITEe1*k$b-OPPRESSIVEk*tc1$bzORANGEg1tbw=",
 "ORCHESTRAq1t/b$-tkORDEALgt.a1uORDINARILYg2t.f1wctkuaORDINARYg1t.kwctaORIENTALq2tac1w-kuORIGINALktb1=kwkuORIGINATEktb1=kwm2-ORLEANSg1tuakw%ORNAMENTq1twkvkw-ORNERYq1twjaOURptOURSp1t%OURSELVESet$c1uz%OUTBREAKp1-+tm2/OUTCROPp1-/te*OUTLIVEp2-ub1zOUTRAGEp1-tm=OUTRAGEOUSp1-tm=k$OUTRIGHTp1-tn1-OUTSETp1-$c2-ujOUTSPOKENp-$*q1/kwOUTSTANDINGp2-$-d1w.bxOUTWARDp1-rj.OVERBEARINGq2zj+c1tbxOVERCAMEq2zj/m1vOVERCOMEq2zj/f1vOVERHAULq2zj)g1uOVERHEADqzj)c1.OVERHEARq2zj)a1tOVERJOYEDq2zk=o1.",
 "OVERLOOKq2zjuh1/OVERNIGHTq1zjwn1-OVERPOWERINGq2zj*p1jbxOVERRUNqzctf1wOVERSPREADq2zj$*tc1.OVERTAKEq2zj-m1/OVERTHROWq1zj!tq1OVERTOOKq2zj-h1/OVERWHELMq2zjrc1uvOWp1OWEq1OWINGq1bxOWNERq1wjOXFORDe1/$yj.",
 "PA*e1PACKET*d1/b-PAGAN*m1:kwPAGODA*k:q1.kPAH*e1PALACE*d1ub$PALISADE*d2ub$m1.PALLET*d1ub-PALLID*d1ub.PALLOR*d1ujPALM*e1vPALSY*g1u%aPAPA*e1*ePARADISE*d1tk.n$PARADOX*d1tk.e2/$PARAGRAPH*d1tk:td2yPARALLEL*d1tkuc2uPARALYZE*d1tkun%PARAMOUNT*d1tkvpw-PARANOIA*d2tkwo1kPARAPET*d1tk*c-PARIS*d1tb$PARISH*d1tb&PARLIAMENT*e1tukvkw-PARLOUR*e1tujPAROXYSM*d1tk/$b2%kvPARROT*d1tk-PARSEE*e1t$aPARTAKE*et-m1/PARTIALITY*et&d1ub-aPARTICULAR*j-b1/skujPARTOOK*et-h1/PAS*e1PASSE*d$m1PASSENGER*d1$kw=j",
 "PASSIONATE*d1&kwb-PASSWORD*d1$rj2.PATERSON*d1-j$kwPATHOS*m1!e$PATIENCE*m1&kw$PATIENT*m1&cw-PATRIOTIC*m1-taf2-b/PATRON*m1-tkwPATRONESS*m1-tkwb$PEACEABLE*a1$k+kuPEAR*c1tPEASANT*c1%kw-PECULIAR*b/si1usjPECULIARLY*b/si1uakuaPEDESTAL*c1.b$-kuPEDESTRIAN*k.c1$-takwPEDRO*a1.tqPEEPHOLE*a1*)q2uPENETRATE*c1wb-tm2-PERCEIVE*j$a1zPERCEPTIVE*j$c1*-bzPERCHANCE*j<d1w$PERDITA*j.a1-kPERFECT*j1yc/-PERFECTLY*j1yb/-uaPERFORATED*j1yktm2-b.PERFORCE*jyq1t$PERFORM*jyg1tvPERHAPS*j)d1*$PERIL*c1tku",
 "PERILOUS*c1tauk$PERIOD*a1tak.PERIODICAL*a2tae1.b/kuPERPENDICULAR*j2*kw.b1/shujPERPETUAL*j*c1<ikuPERPLEXED*j*uc1/$-PERSEVERANCE*j2$kza1tkw$PERSIAN*j1(kwPERSIST*j$b1$-PERSPECTIVE*j$*c1/-bzPERSPICACIOUS*j2$*k/m1&k$PERSPIRATION*j2$*btm1&kwPERSUADE*j$rm1.PERSUASION*j$rm1(kwPERU*kti1PERUSAL*kti1%kuPERVERSENESS*jzj1$wc$PETER*a1-jPETERSBURG*a1-j%+j2:PETITION*b-b1&kwPETTICOAT*c1-a/q2-PETULANCE*c1<kukw$PEW*si1PEWTER*si1-jPHAETONym1b-kwPHANTOMym1kwPHARMACOPOEIAye2tvk/k*a1kPHASEym1%",
 "PHENOMENAybwe1vkwkPHENOMENONybwe1vkwe2wPHILOSOPHERybue1$kyjPHILOSOPHICALyb2uk$e1yb/kuPHILOSOPHYybue1$kyaPHONOGRAPHyq1wk:td2yPHOSPHOROUSye1$yjk$PHOTOGRAPHyk-e1:tkyPHOTOGRAPHERyf1-k:tdyPHRASEytm1%PHYSIOLOGYyb2%ae1uk=aPIANOFORTE*ad2wkyq1t-aPICCADILLY*b2/k.b1uaPICTURESQUE*b2/<ktc1$/PIER*a1tPIERCE*b1t$PIETY*n1b-aPILLAR*b1ujPILOT*n1uk-PINEAPPLE*n1wd2*kuPINT*n1w-PIOUS*n1k$PIRATE*n1td-PITEOUS*b1-ak$PITIABLE*b1-ak+kuPITIFUL*b1-bykuPITILESS*b1-buc$PIXIE*b1/$aPIZZA*a1-$kPLAGUE*um1:",
 "PLAID*ud1.PLANET*ud1wb-PLANTATION*udw-m1&kwPLAQUE*ud1/PLATEAU*ud-q1PLEADING*ua1.bxPLEASANT*uc1%kw-PLEASANTRY*uc1%kw-taPLEASURE*uc1(jPLEDGE*uc1=PLENTIFUL*uc1w-bykuPLEURISY*uh1tb$aPLUMB*uf1vPOCKET*e1/b-POEM*q1kvPOET*q1b-POETIC*qc1-b/POETRY*q1b-taPOKY*q1/aPOLAR*q1ujPOLICE*kua1$POLICEMAN*kua1$vkwPOLITE*kun1-POLITENESS*kun1-wc$POLITICS*e1ub-b/$POLLARD*e1uj.POLYGLOT*e1ua:ue2-PONDEROUS*e1w.jk$PONDICHERRY*e2w.b<c1taPONY*q1waPOPULAR*e1*skujPOPULATION*e2*skum1&kwPOPULOUS*e1*shuk$",
 "PORCELAIN*q1t$kubwPORPOISE*q1t*k$PORTRAIT*q1t-tb-PORTSMOUTH*q1t-$vk!PORTUGUESE*q2t-sh:a1%POSITIVE*e1%b-bzPOSSE*e1$aPOSSESS*k%c1$POSSESSION*k%c1&kwPOSSIBILITY*e2$k+b1ub-aPOSSIBLE*e1$k+kuPOST*q1$-POSTERITY*e$-c1tb-aPOSTMAN*q1$-vkwPOSTMORTEM*q$-vg1t-kvPOTATO*k-m1-qPOTENCY*q1-kw$aPOTENT*q1-kw-POTION*q1&kwPOULTRY*q1u-taPOUR*q1tPOWWOW*p1rpPRACTICABLE*td1/-k/k+kuPRACTICALLY*td1/-b/uaPRACTICE*td1/-b$PRACTISE*td1/-b$PRAIRIE*tc1taPRAYER*tc1tPRECEDE*tb$a1.PRECEDING*ta$a1.bx",
 "PRECIPICE*tc1$k*b$PRECIPITOUS*tb$b1*b-k$PRECISE*tb$n1$PRECISELY*ta$n1$uaPREFER*tbyj1PREFERENCE*tc1yjkw$PREJUDICE*tc1=k.b$PRELIMINARY*tbub1vkwc2taPREMATURE*ta2vk-h1tPREMIUM*ta1vakvPRENTICE*tc1w-b$PREPARE*tb*c1tPREPOSTEROUS*tb*e1$-jk$PRESAGE*tc1$b=PRESBYTERIAN*tc2%+b-a1takwPRESENTIMENT*tb%c1w-kvkw-PRESERVE*tb%j1zPRESSURE*tc1&jPRESUMABLY*tb%i1vk+uaPRESUME*tb%i1vPRESUMING*ta%si1vbxPRETENCE*tb-c1w$PRETEND*tb-c1w.PRETERNATURAL*ta2-jwd1<jkuPRETTY*tb1-aPREVAIL*tbzm1uPREVENT*tbzc1w-",
 "PREVIOUS*ta1zak$PRICK*ta1/PRIEST*ta1$-PRIESTESS*ta1$-b$PRIESTHOOD*ta1$!h.PRIMAL*tn1vkuPRIMITIVE*ta1vb-bzPRINCIPAL*tb1w$k*kuPRIOR*tn1jPRISONER*tb1%kwjPRIVACY*tn1zk$aPRIVATE*tn1zb-PRIVILEGE*tb1zkub=PROCEDURE*tk$a1=jPROCEED*tk$a1.PROCESS*te1$c$PROCURE*tq/sh1tPRODIGIOUS*tk.b1=k$PRODUCE*tk.i1$PROFANE*tkym1wPROFESSED*tkyc1$-PROFESSOR*tkyc1$jPROFICIENCY*tkyb1&kw$aPROFILE*tq1ynuPROFITABLE*te1yb-k+kuPROFOUND*tkyp1w.PROGRESS*tq1:tc$PROMETHEUS*tkva1!ak$PROMISE*te1vb$",
 "PROMONTORY*te1vkw-q2taPROMOTE*tkvq1-PROMOTION*tkvq1&kwPRONOUNCE*tkwp1w$PROPER*te1*jPROPHET*te1yb-PROPOSAL*tk*q1%kuPROPOSE*tk*q1%PROPRIETOR*tk*tn1b-jPROPRIETY*tk*tn1b-aPROSECUTION*te2$k/si1&kwPROSPECT*te1$*c/-PROSPERITY*te$*c1tb-aPROSPEROUS*te1$*jk$PROTECT*tk-c1/-PROTECTIVE*tk-c1/-bzPROTEIN*tq1-awPROTEST*tq1-c2$-PROUST*ti1$-PROVE*ti1zPROVIDE*tkzn1.PROVOKE*tkzq1/PROW*tp1PROWESS*tp1b$PROXIMITY*te/$b1vb-aPSYCHE$n1/aPSYCHOLOGIST$n/e1uk=b$-PUDDING*h1.bxPULPIT*h1u*b-PUNCHEON*f1w<kw",
 "PUNCTUAL*f1x/<ikuPUNCTUALITY*f2x/<id1ub-aPUNGENT*f1w=kw-PUNY*si1waPUPIL*si1*kuPURCHASE*j1<k$PURE*sh1tPURIFICATION*sh2tayb/m1&kwPURIFY*sh1tkyn2PURITY*sh1tb-aPURPOSE*j1*k$PURSUE*j$i1PURSUIT*j$i1-PUSHOVER*h1&q2zj",
 "QUADRANT/re1.tkw-QUADRILLE/rk.tb1uQUAFF/re1yQUALIFIED/re1ukyn2.QUALITY/re1ub-aQUANTITY/re1w-b-aQUARREL/rg1tkuQUARRY/rg1taQUARTER/rg1t-jQUARTO/rg1t-qQUESTION/rc1$<kwQUESTIONABLE/rc1$<kwk+kuQUICKSILVER/rb1/$b2uzjQUIET/rn1b-QUIETUDE/rb1nb-i2.QUINTESSENTIALLY/rb2w-b$c1w&kuaQUIVER/rb1zj",
 "RAte1RADIANCEtm1.akw$RADIANTtm1.akw-RADIATEtm1.am2-RADIOACTIVEtm2.aqd1/-bzRADIUStm1.ak$RAGGEDtd1:b.RAMADANtd2vk.e1wRAMPAGEtdv*m1=RAMPARTtd1v*et-RAPIERtm1*ajRASCALtd1$/duRATIONtd1&kwRATIONALtd1&kwkuRATTLESNAKEtd1-ku$wm2/RAVENtm1zkwRAZORtm1%jREACTtad1/-REACTIONtad1/&kwREADABLEta1.k+kuREADERta1.jREADILYtc1.kuaREADINESStc1.bwc$READINGta1.bxREALISATIONta2kub%m1&kwREALISEta1kun2%REALISMta1kub2%kvREALITYtad1ub-aREALIZEta1kun2%REALLYta1kuaREAPPEARta2k*a1jREARWARDta1trj.",
 "REBELLIOUStb+c1usk$RECALLta/e1uRECEIPTtb$a1-RECEIVEtb$a1zRECENTta1$kw-RECEPTACLEtb$c1*-k/kuRECITALtb$n1-kuRECLAIMta/um1vRECOGNISEtc1/k:wn2%RECOGNIZABLEtc1/k:wn2%k+kuRECOILta/o1uRECOLLECTtc2/kuc1/-RECOMMENDtc2/kvc1w.RECOMMENDATIONtc2/kvcw.m1&kwRECOMPENSEtc1/kv*c2w$RECONSIDERta2/kw$b1.jRECOVERtb/f1zjRECOVERYtb/f1zjaREDDISHtc1.b$)REFERENCEtc1yjkw$REFINEDtbyn1w.REFLECTIONtbyuc1/&kwREFLECTIVELYtbyuc1/-bzuaREFUGEtc1ysi=REFUNDtayf1w.REFUSALtaysi1%kuREGALta1:kuREGARDLESStb:e1t.ub$",
 "REGENTta1=kw-REGIMEtk(a1vREGIMENTtc1=kvc2w-REGIONta1=kwREGISTEREDtc1=b$-j.REGRETtb:tc1-REGULARtc1:skujREINCARNATIONta2bw/etwm1&kwREJECTta1=c2/-RELAPSEtaud1*$RELATEDtaum1-b.RELATIONSHIPtbum1&kw&b2*RELATIVEtc1uk-bzRELEARNtauj1wRELEASEtbua1$RELIABLEtbun1k+kuRELIANCEtbun1kw$RELICtc1ub/RELIEVEDtaua1z.RELIGIONtbub1=kwRELIGIOUStbub1=k$RELINQUISHtbub1x/rb&RELISHtc1ub&RELYtbun1REMAINStavm1w%REMARKABLEtavj1/k+kuREMINDtavn1w.REMINISCENCEtc2vkwb1$kw$REMNANTtc1vwkw-REMOVALtbvi1zku",
 "REMOVEtbvi1zREPAYta*m1REPLYta*un1REPRESENTtc2*tb%c1w-REPRESENTATIONtc2*ta%cw-m1&kwREPRESSta*tc1$REPROOFta*ti1yREPTILEtc1*-buREPULSIVEtb*f1u$bzREPUTABLEtc1*sh-k+kuREPUTATIONtc2*sk-m1&kwREQUIREtb/rn1jREQUISITEtc1/rb%b-RESCUEtc1$/siRESEARCHtb$j1<RESEMBLANCEta%c1v+ukw$RESIDENCEtc1%b.kw$RESIDENTtc1%b.kw-RESIGNEDta%n1w.RESOLUTEtc1%kui2-RESOURCEta1$qt$RESPECTtb$*c1/-RESPECTABLEtb$*c1/-k+kuRESPECTIVEtb$*c1/-bzRESPITEtc1$*b-RESPONSIBILITYtb$*e2w$k+b1ub-aRESPONSIBLEtb$*e1w$k+ku",
 "RESTLESStc1$-uc$RESTORATIONtc2$-ktm1&kwRETICENCEtc1-b$kw$RETIREtb-n1jRETIREDta-n1k.RETREATta-ta1-RETRIBUTIONtc2-tk+si1&kwRETRIEVEtb-ta1zREUNITEta2siwn1-REVEILLEtc1zkuaREVENUEtc1zkwsi2REVERENCEtc1zjkw$REVERENDtc1zjkw.REVERIEtc1zjaREVIEWtbzsi1REVIVALtbzn1zkuREVOLVERtbze1uzctREWARDtbrg1t.REWRITEta1tn2-REYNOLDStc1wku.%RHEUMATICthvd1-b/RHINOtn1wqRHIZOTOMISTtn%e1-kvb$-RICHARDtb&d1t.RICHERta1&mRICHLYta1<uaRIDGEtb1=RIDICULEtb1.k/si2uRIDICULOUStb.b1/skuk$RIDICULOUSNESStb.b1/skuk$wc$",
 "RIFLEtn1ykuRIGHTEOUStn1<k$RIOTtn1k-RIOTOUStn1k-k$RISIBLEtb1%k+kuRIVALtn1zkuRIVERtb1zjROBBERYte1+jaRODENTtq1.kw-ROGERte1=jROGUEtq1:ROLLtq1uROMANtq1vewROMANCEtqvd1w$ROMANStq1vkw%ROMANTICtqvd1w-b/ROMEOtq1vaq2RONNIEte1waROSStg1$ROSYtq1%aROTARYtq1-jaROTTERDAMte1-j.d2vROUTEti1-ROUTINEti-a1wROWtp1ROYALTYto1ku-aRUBBERYtf1+jaRUDIMENTARYti2.kvc1w-jaRUINti1kwRUMBLEtf1v+uRUNAWAYtf1wkrm2RUSSIANtf1&kwRUSTLEtf1$kuRUTHLESSti1!ub$",
 "SABBATH$d1+k!SACRA$d1/tkSACRED$m1/tb.SADDLEBAG$d1.ku+d2:SAFETY$m1y-aSAGACIOUS$k:m1&k$SAITH$c1!SAKI$e1/aSALAD$d1uk.SALARY$d1ujaSALESMAN$m1u%vkwSALLOW$d1uqSALLY$d1uaSALTY$e1u-aSALUTATION$d2usk-m1&kwSALUTE$kui1-SALVATION$duzm1&kwSAMUEL$kvq1kSANCTIFIED$d1x/-kyn2.SANCTUM$d1x/-kvSANDMAN$d1w.vdwSANGUINE$d1xrbwSARAH$c1tkSARCASTIC$et/d1$-b/SARCASTICALLY$et/d1$-b/kuaSATAN$m1-kwSATISFACTORY$d2-b$yd1/-jaSATISFY$d1-b$ynSATURDAY$d1-j.aSAUCEPAN$g1$*d2wSAUSAGE$g1$b=SAVANNAH$kzd1wkSAVOR$m1zj",
 "SAVORY$m1zjaSCALY$/m1uaSCARCE$/c1t$SCENERY$a1wjaSCEPTIC$/c1*-b/SCEPTICAL$/c1*-b/kuSCHOLAR$/e1ujSCHOOLMASTER$/i1uve2$-jSCISSORS$b1%j%SCORESBY$/q1t%+aSCORPION$/g1t*akwSCOW$/p1SCRIPTURAL$/tb1*<jkuSCRIPTURE$/ta1*<jSCROLL$/tq1uSCRUPLE$/ti1*kuSCULLERY$/f1ujaSCURRY$/j1aSCYTHE$n1#SEAWARD$a1rj.SECLUDED$b/ui1.b.SECONDARY$c1/kw.c2taSECRECY$a1/ta$aSECRET$a1/tb-SECRETARY$c1/tb-c2taSECURE$b/sh1tSECURITY$b/sh1tb-aSEIZE$a1%SELECT$buc1/-SELECTION$buc1/&kwSELFLESS$c1uyub$SEMI$c1vnSENIOR$a1wsj",
 "SENSATION$cw$m1&kwSENSIBLE$c1w$k+kuSENSITIVE$c1w$b-bzSENTIMENT$c1w-kvkw-SENTIMENTAL$c2w-kvc1w-kuSEPARATE$c1*ctk-SEPTEMBER$c*-c1v+jSEQUEL$a1/rkuSEQUENCE$a1/rkw$SERENE$kta1wSERGEANT$e1t=kw-SERIES$a1ta%SERIOUS$a1tak$SERIOUSLY$a1jak$uaSERPENT$c1t*cw-SERPENTINE$j1*kw-a2wSERVICE$j1zb$SERVICEABLE$j1zb$k+kuSERVILE$j1zbuSEVENTEEN$c1zkw-a1wSEVENTY$c1zkw-aSEVERE$bza1tSEVERITY$bzc1tb-aSEWARD$i1j.SEWING$q1bxSHADOWY&d1.qaSHADY&m1.aSHAKEN&m1/kwSHALL&duSHALLOW&d1uqSHALT&d1u-SHAM&f1v",
 "SHAMEFUL&m1vyhuSHANT&e1w-SHAVEN&m1zkwSHEATHING&a1#bxSHEAVES&b1z%SHEPHERD&c1*j.SHERLOCK&j1ue/SHES&a1%SHINGLE&b1x:kuSHINY&n1waSHIRE&n1jSHIRR&j1SHIVER&b1zjSHOE&i1SHOPKEEPER&e1*/a2*jSHORTBREAD&q1t-+tc.SHORTHAND&g1t-)d2w.SHOULDER&q1u.jSHOULDNA&h1.wkSHOULDNT&h1.kw-SHOVEL&f1zkuSHRUBBERY&tf1+jaSHUFTI&h1y-aSI$a1SIDEBOARD$n1.+q2t.SIDEWAYS$n1.rm2%SIGNATURE$b1:wk<jSIGNET$b1:wb-SILAS$n1uk$SILENCE$n1ukw$SILENT$n1ukw-SILHOUETTE$b2uic1-SILVERY$b1uzjaSIMILAR$b1vskujSIMILARITY$b2vkud1tb-a",
 "SIMON$n1vkwSIMULTANEOUSLY$n2vku-m1wak$uaSINCERE$bw$a1tSINCERELY$bw$a1kuaSINEWY$b1wsiaSINGLE$b1x:kuSINGLY$b1x:uaSINGULAR$b1x:skujSINISTER$b1wb$-jSINUOUS$b1wsik$SINUS$n1wk$SIRE$n1jSITUATED$b1<im2-b.SITUATION$b2<im1&kwSIXTEEN$b1/$-a1wSKELETON$/c1ub-kwSKI$/a1SKYLIGHT$/n1un2-SLAVERY$um1zjaSLEDGE$uc1=SLIMY$un1vaSLINGSHOT$ub1x&e2-SLIPPERY$ub1*jaSLOVAK$uq1zd/SLUICE$ui1$SMOKY$vq1/aSMOLLETT$ve1ub-SMOOTH$vi1#SNOWY$wq1aSOCIABLE$q1&k+kuSOCIAL$q1&kuSOCIETY$k$n1b-aSOFA$q1ykSOFT$g1y-",
 "SOFTEN$g1ykwSOFTLY$e1y-uaSOLAR$q1ujSOLDER$e1.jSOLDIER$q1u=jSOLEMN$e1ukvSOLILOQUY$kub1uk/raSOLITARY$e1ub-c2taSOLUBLE$e1usk+kuSOMBRE$e1v+jSOMEBODY$f1v+e2.aSOMETHING$f1v!bxSOMEWHERE$f1vrctSON$f1wSONG$g1xSONNY$f1waSONOROUS$kwq1tk$SOOT$h1-SOOTHE$i1#SOOTY$h1-aSOPHIA$qyn1kSOPHISTICATED$kyb1$-k/m2-b.SORCERY$g1t$jaSORROW$e1tqSORROWFUL$e1tqyh2uSORRY$e1taSOUL$q1uSOUNDLESSLY$p1w.ub$uaSOUP$i1*SOUR$p1tSOURCE$q1t$SOUTHERN$f1#jwSOUTHWARD$p1!rj2.SOVEREIGN$e1ztbwSOWN$q1wSPACIOUS$*m1&k$",
 "SPANIARD$*d1wsj.SPARROW$*d1tqSPASMODIC$*d%ve1.b/SPECIES$*a1&a%SPECIFIC$*b$b1yb/SPECTACLE$*c1/-k/kuSPECTATOR$*c1/-m-jSPECULATE$*c1/skum2-SPECULATION$*c2/skum1&kwSPERMACETI$*j2vk$c1-aSPHERE$ya1tSPHINX$yb1x/$SPINACH$*b1wb<SPINAL$*n1wkuSPIRACLE$*n1tk/kuSPIRE$*n1jSPIRIT$*b1tb-SPIRITUAL$*b1tb<ikuSPITZBERGEN$*b1-$+j2:kwSPLENDOUR$*uc1w.jSPOKEN$*q1/kwSPONGE$*f1w=SPORTSMANSHIP$*q1t-$vkw&b2*SQUABBLE$/re1+kuSQUAT$/re1-SQUIRE$/rn1jSQUIRREL$/rj1kuSTALWART$-g1uret-STANDARD$-d1w.j.",
 "STAPLE$-m1*kuSTARBOARD$-e1t+k.STATEROOM$-m1-ti2vSTATIONARY$-m1&kwc2taSTATUE$-d1<iSTATURE$-d1<itSTATUS$-m1-k$STEAK$-m1/STEALTHY$-c1u!aSTEERSMAN$-a1t%vkwSTEPHEN$-a1zkwSTERTOROUS$-j1-jk$STEWARD$-i1j.STILETTO$-buc1-qSTOCKADE$-e/m1.STOLEN$-q1ukwSTOMACH$-f1vk/STONEMASON$-q1wvm2$kwSTONY$-q1waSTOOD$-h1.STORYTELLER$-q1ta-c2ujSTOVEPIPE$-q1z*n2*STRAIGHTFORWARD$-tm2-yg1trj.STRANGULATION$-td2xshum1&kwSTRATEGY$-td1-b=aSTRAWBERRY$-te1+jaSTRENGTH$-tc1x/!STRENGTHEN$-tc1x/!kw",
 "STRENUOUSLY$-tc1wsik$uaSTRIDENT$-tn1.kw-STROLL$-tq1uSTRONG$-tg1xSTRUMPET$-tf1v*b-STUBBORN$-f1+jwSTUDENT$-i1.kw-STUDIOUS$-i1.ak$STUPID$-i1*b.STUPOR$-i1*qtSUBCONSCIOUS$k+/e1w&k$SUBJECTIVE$k+=c1/-bzSUBMISSION$k+vb1$&kwSUBORDINATE$k+q1.kwm2-SUBSEQUENT$f1+$a2/rkw-SUBSTANCE$f1+$-kw$SUBSTITUTE$f1+$-b-i2-SUBTERRANEAN$f2+-ktm1wakwSUBTLE$f1-kuSUBTLETY$f1-ku-aSUCCEED$k/$a1.SUCCESS$k/$c1$SUCCESSIVE$k/$c1$bzSUCCUBUS$f1/sk+k$SUFFICE$kyn1$SUFFICIENT$kyb1&kw-SUGAR&h1:jSUGGEST$k:=c1$-",
 "SUGGESTION$k:=c1$<kwSUGGESTIVE$k:=c1$-bzSUICIDE$i1b$n2.SUIT$i1-SUITABLE$i1-d+kuSUITE$ra1-SUMACH&i1vd2/SUMATRA$hve1-tkSUMMARY$f1vjaSUNDAY$f1w.aSUNDIAL$f1w.n2kuSUNSET$f1w$c2-SUPERB$h*j1+SUPERFICIAL$i2*jyb1&kuSUPERFLUOUS$h*j1yuik$SUPERINTENDENT$i2*jbw-c1w.cw-SUPERIOR$k*a1tajSUPERIORITY$k*a2tag1tb-aSUPERNATURAL$i2*jwd1<jkuSUPERSTITION$i2*j$-b1&kwSUPERSTITIOUS$i2*j$-b1&k$SUPERVISOR$i1*jzn2%jSUPPLEMENTARY$f2*ukvc1w-jaSUPPLY$k*un1SUPPORT$k*q1t-SUPPOSE$k*q1%SUPPOSEDLY$k*q1%b.ua",
 "SUPPRESS$k*tc1$SUPREMACY$k*tc1vk$aSUPREME$k*ta1vSURFACE$j1yb$SURLY$h1tuaSURREY$j1aSURROUND$ktp1w.SURROUNDINGS$jp1w.bx%SURVEY$j1zm2SURVIVAL$jzn1zkuSURVIVOR$jzn1zjSUSAN$i1%kwSUSPECT$k$*c1/-SUSPEND$k$*c1w.SUSPENSE$k$*c1w$SWAB$re1+SWALLOW$re1uqSWAMP$re1v*SWAP$re1*SWARM$rg1tvSWART$rq1t-SWEAR$rc1tSWEAT$rc1-SWOLLEN$rq1ukwSWORD$q1t.SWORE$rq1tSWORN$rq1twSYBIL$b1+kuSYMPATHY$b1v*k!aSYNONYMOUS$bwe1wkvk$",
 "TA-e1TAHITI-k)a1-aTAIWAN-n1re1wTAKEN-m1/kwTALKATIVE-g1/k-bzTALKING-e1/bxTALLOW-d1uqTALLY-d1uaTAMBOURINE-d2v+kta1wTANGLE-d1x:kuTARGET-e1t:b-TARPAULIN-et*g1ubwTARRY-d1taTARTAR-e1t-jTASTE-m1$-TATTOO-d-i1TEAPOT-a1*e2-TEAR-c1tTEARFUL-a1kyhuTECHNICAL-c1/wb/kuTEDIOUS-a1.ak$TELEGRAM-c1uk:td2vTELEGRAPH-c1uk:td2yTELESCOPE-c1ub$/q2*TEMPERAMENT-c1v*jkvkw-TEMPERANCE-c1v*jkw$TEMPERATE-c1v*jb-TEMPERATURE-c1v*jk<jTEMPESTUOUS-cv*c1$<ik$TEMPORARILY-c2v*ktc1tkuaTEMPORARY-c1v*ktc2ta",
 "TENDENCY-c1w.kw$aTENTACLE-c1w-k/kuTENURE-c1wsjTERRESTRIAL-ktc1$-takuTERRIBLE-c1tk+kuTERRITORY-c1tb-q2taTERTIARY-j1&ac2taTESTAMENT-c1$-kvkw-TESTIMONY-c1$-kvq2waTEXAS-c1/$k$THAMES-c1v%THANKEE!d1x/aTHAR-e1tTHEATER!a1k-jTHEATRE!a1k-jTHEATRICAL!ad1-tb/kuTHEE#a1THEIRS#c1%THEMSELVES#kv$c1uz%THENCE#c1w$THEORY!a1jaTHERAPEUTIC!c2tk*si1-b/THEREABOUTS#c1tk+p2-$THEREBY#c2t+n1THEREIN#c2tb1wTHEREUPON#c1tk*e2wTHEREWITH#c2trb1!THEYD#m1.THEYLL#m1uTHEYVE#m1zTHINE#n1wTHOMAS-e1vk$THOROUGH!j1q",
 "THOU#p1THREAT!tc1-THREATEN!tc1-kwTHROUGHOUT!tip1-THROWN!tq1wTHUMB!f1vTHUNDERCLAP!f1w.j/ud2*THUNDERSTORM!f1w.j$-g2tvTHURSDAY!j1%.aTHWART-rg1t-THY#n1THYSELF#n$c1uyTIDY-n1.aTIGER-n1:jTINGE-b1xTINY-n1waTIPTOE-b1*-q2TIRE-n1jTITLE-n1-kuTOBACCO-k+d1/qTOBOGGAN-k+e1:kwTODAY-k.m1TOE-q1TOGA-q1:kTOGETHER-h:c1#jTOKEN-q1/kwTOLERABLE-e1ujk+kuTOLERATION-e2uktm1&kwTOLL-q1uTOMAHAWK-e1vk)g2/TOMB-i1vTOMORROW-kvg1tqTON-f1wTONGS-g1x%TONGUE-f1xTONIGHT-kwn1-TONY-q1waTOOTHACHE-i1!m/",
 "TOOTHLESSLY-i1!ub$uaTOPMOST-e1*vq2$-TORMENT-gtvc1w-TORRENT-g1tkw-TORTOISE-g1t-k$TOTAL-q1-kuTOTTENHAM-e1-kwkvTOUCH-f1<TOUR-h1tTOWARD-krg1t.TOWNSMAN-p1w%vkwTOY-q1sTRAGEDY-tf1=b.aTRANQUIL-td1x/rbuTRANQUILLITY-tdx/rb1ub-aTRANSACTION-tdw$d1/&kwTRANSFER-tdw$yj1TRANSFUSION-tdw$ysi1(kwTRANSIENT-td1w&kw-TRANSITION-tdw%b1&kwTRANSITORY-td1w$b-q2taTRANSPARENT-tdw$*d1tkw-TRANSPIRE-tdw$*n1jTRANSPORTATION-td2w$*j-m1&kwTRANSPORTER-tdw$*q1t-jTRANSVERSE-tdw$zj1$TREACHEROUS-tc1<jk$",
 "TREACHERY-tc1<jaTREMENDOUS-tbvc1w.k$TREMULOUS-tc1vskuk$TRIAL-tn1kuTRIANGULAR-tnd1x:skujTRIFLE-tn1ykuTRINKET-tb1x/b-TRIPOD-tn1*e.TRIUMPH-tnf1vyTRIUMPHANT-tnf1vykw-TRIVIAL-ta1zakuTROLL-tq1uTROMBONE-tev+q1wTROPHY-tq1yaTROUBLE-tf1+kuTROUGH-te1yTRUSTWORTHY-tf1$-rj2#aTRUTH-ti1!TUESDAY-i1%.aTULIP-i1ub*TUMULT-i1vku-TUMULTUOUS-ivf1u<ik$TURANIAN-htm1wakwTURPENTINE-j1*kw-n2wTUTOR-i1-jTWENTIETH-rc1w-ab!TWILIGHT-rn1un2-TWOPENCE-f1*kw$TYPEWRITER-n1*tn2-jTYPEWRITING-n1*tn2-bx",
 "TYPEWRITTEN-n1*tb2-kwTYPHOON-nyi1wTYRANT-n1tkw-",
 "ULTIMATEf1u-kvb-ULTRASONICf2u-tk$e1wb/UMBRELLAkv+tc1ukUNABATEDf2wk+m1-b.UNABLEkwm1+kuUNACCOUNTABLEf2wk/p1w-k+kuUNALTERABLEkwg1u-jk+kuUNARMEDkwe1tv.UNASSUMINGf2wk$i1vbxUNAWARESf2wkrc1t%UNCLEf1x/kuUNCOMFORTABLEkw/f1vy-k+kuUNCOMPLICATEDkw/e1v*ub/m2-c.UNCONQUERABLEkw/e1x/jk+kuUNCOUTHkw/i1!UNCTUOUSf1x/<ik$UNDENIABLEf2w.bwn1k+kuUNDERGOf2w.j:q1UNDERGROUNDf2w.j:tp1w.UNDERNEATHf2w.jwa1!UNDERSTANDf2w.j$-d1w.UNDERSTOODf2w.j$-h1.UNDERTAKEf2w.j-m1/UNDERTOOKf2w.j-h1/UNDOkw.i1",
 "UNEARTHLYkwj1!uaUNERRINGkwj1bxUNEXPLOREDf2wb/$*uq1t.UNFATHOMABLEkwyd1#kvk+kuUNFITkwyb1-UNFOLDEDkwyq1u.k.UNFORESEENf2wyqt$a1wUNFORTUNATELYkwyq1t-shwk-uaUNGODLYkw:e1.uaUNGOVERNABLEkw:f1zjwk+kuUNHELPFULkw)c1u*yhuUNICORNsi1wk/g2twUNIMAGINABLEf2wbvd1=bwk+kuUNINHABITABLEf2wbw)d1+b-k+kuUNINHABITEDf2wbw)d1+b-b.UNIONsi1wscwUNIQUEsi1wa/UNITEsiwn1-UNIVERSALsi2wkzj1$kuUNKNOWINGkwq1bxUNKNOWNkwq1wUNMISTAKABLEf2wvb$-m1/k+kuUNMOLESTEDf2wvkuc1$-b.UNNATURALkwd1<jkuUNNECESSARYkwc1$b$c2ta",
 "UNOBSTRUCTEDf2wk+$-tf1/-b.UNPARDONABLEkw*e1t.kwk+kuUNPATRIOTICf2w*d-tae1-b/UNPOPULARf2w*e1*skudtUNPREPAREDf2w*ta*c1.UNREALkwta1kuUNREASONABLEkwta1%kwk+kuUNSELFCONSCIOUSf2w$cuy/e1w&k$UNTILkw-b1uUNTOf1w-iUNTRIEDkw-tn1.UNWITTINGkwrb1-bxUNWORTHYkwrj1#aUPHELDk*)c1u.UPONk*e1wUPSETk*$c1-UPSHOTf1*&e2-UPSTAIRSf1*$-d1j%UPWARDf1*rj.USAGEsi1$b=USEFULsi1$ykuUSELESSsi1$ub$USUALsi1(ikuUSURPATIONsi2$j*m1&kwUTILITYsi-b1ub-aUTMOSTf1-vq2$-UTTERANCEf1-jkw$",
 "VACANTzm1/kw-VACATIONzm/m1&kwVAGABONDzd1:k+e2w.VAGRANTzm1:tkw-VAGUEzm1:VALIANTzd1uskw-VALLEYzd1uaVALUABLEzd1usik+kuVALUEzd1usiVAMPIREzd1v*njVAPORzm1*jVAPORYzm1*jaVAPOURzm1*qtVARIETYzktn1b-aVARIOUSzc1tak$VARNAze1twkVEzc1VEGETABLEzc1=-k+kuVEGETATIONzc2=b-m1&kwVEHEMENCEza1kvkw$VELVETzc1uzb-VENERABLEzc1wjk+kuVENETIANzkwa1&kwVENGEANCEzc1w=kw$VENTILATIONzc2w-f1um&kwVENTILATORzc1w-f2um-jVENUSza1wk$VERBATIMzj+m1-bvVERDUREzj1=jVERIFICATIONzc2tayb/m1&kwVERILYzc1tauaVERITABLEzc1tb-k+ku",
 "VERSIONzj1(kwVERTEBRAzj1-b+tkVESTIBULEzc1$-k+si2uVESTIGEzc1$-b=VETERANzc1-jkwVIALzn1kuVIBRATIONzn+tm1&kwVICEzn1$aVICTORIAzb/-q1takVICTORYzb1/-jaVIEWzsi1VIGILANCEzb1=kukw$VIGOROUSzb1:jk$VIGOURzb1:jVILLAzb1ukVILLAINzb1ukwVILLAINOUSzb1ukwk$VILLAINYzb1ukwaVINDICTIVEzbw.b1/-bzVINEGARzb1wk:jVINEYARDzb1wsj.VIOLENCEzn1kukw$VIOLENTzn1kukw-VIOLETzn1kub-VIOLINzn2kub1wVIRGINIAzj=b1wskVIRTUALLYzj1<ikuaVIRTUEzj1-siVIRTUOUSzj1<ik$VISIBLEzb1%k+kuVISUALzb1(ikuVITALzn1-kuVITALITYzn-d1ub-a",
 "VITRIOLzb1-takuVIVARIUMznzc1takvVOCATIONzq/m1&kwVOGUEzq1:VOLCANICzeu/d1wb/VOLITIONzqub1&kwVOLUMEze1usivVOLUNTARILYze1ukw-c2tkuaVOLUNTARYze1ukw-j2aVOLUPTUOUSzkuf1*<ik$VOWzp1VULGARzf1u:j",
 "WADre1.WAISTCOATrc1$/k-WALLETre1ub-WALNUTrg1uwf2-WALRUSrg1utk$WALTZrg1u-$WANre1wWANDERre1w.jWARDrg1t.WARILYrd1tkuaWARLIKErg1tun2/WARMrg1tvWARMTHrg1tv!WARNrg1twWARPrq1t*WARRANTrg1tkw-WARRIORrg1tajWARTrg1t-WASHre1&WASNTri1%kw-WASTErm1$-WATCHMAKERre1<vm2/jWATERLOOrg2-jui1WATERYrg1-jaWAYSIDErm1$n2.WEAKNESSra1/wb$WEALTHrc1u!WEALTHYrc1u!aWEARISOMEra1ta$kvWEATHERrc1#jWEDGErc1=WEDNESDAYrc1w%.mWEIRDra1t.WERENTrj1w-WESTMINSTERrc1$-vb2w$-jWESTWARDrc1$-rj.WHALEBONErm1u+q2wWHARFrg1ty",
 "WHARVESrg1tz%WHATEVERrk-c1zjWHATSOEVERrf2-$qc1zjWHEELBARROWra1u+d2tqWHENEVERrcwc1zjWHEREABOUTSrc1tk+p2-$WHEREASrctd1%WHEREBYrct+n1WHEREFORErc1yqtWHEREINrctb1wWHEREOFrctf1zWHEREONrcte1wWHEREUPONrc2tk*e1wWHEREVERrctc1zjWHICHEVERrb<c1zjWHILSTrn1u$-WHISTLErb1$kuWHITENESSrn1-wb$WHITISHrn1-b&WHOD)i1.WHOEVER)ic1zjWHOLESALE)q1u$m2uWHOLL)i1uWHOLLY)q1uaWHOM)i1vWHOMSOEVER)i2v$qc1zjWHOSE)i1%WHOSOEVER)i2$qc1zjWICKEDrb1/b.WIDESPREADrn1.$*tc1.WIGWAMrb1:revWILHELMINArb2ukva1wkWILLIAMrb1uskv",
 "WILYrn1uaWINCHESTERrb1w<c2$-jWINDLASSrb1w.uk$WINDSORrb1w%jWINDWARDrb1w.rk.WIRErn1jWISDOMrb1%.kvWITCHERYrb1<jaWITHrb#WITHALrb#g1uWITHDRAWrb#.tg1WITHDRAWNrb#.tg1wWITHDREWrb#.ti1WITHINrb#b1wWITHOUTrb#p1-WITHSTANDrb!$-d1w.WITNESSrb1-wb$WIZARDrb1%j.WIZARDRYrb1%j.taWOErq1WOKENrq1/kwWOLFrh1uyWOLVESrh1uz%WONrf1wWONDERrf1w.jWONDROUSrf1w.tk$WOODrh1.WOODENrh1.kwWOODSHEDrh1.&c2.WOODYrh1.aWOOLrh1uWOOLLENrh1ukwWORErq1tWORNrq1twWORRYrj1aWOULDNTrh1.kw-WOUNDri1w.WOVENrq1zkwWREATHSta1#%",
 "WRETCHtc1-<WRETCHEDtc1<b.WRONGtg1x",
 "XI%n1",
 "YAsf1YAHse1YEsa1YEAsm1YESTERDAYsc1$-j.aYOGURTsq1:j-YORKSHIREsg1t/&atYOUDsi1.YOULLsi1uYOUNGsf1xYOUNGERsf1x:jYOUNGESTsf1x:k$-YOUREsh1tYOURNsh1twYOURSELFsgt$c1uyYOURSELVESsgt$c1uz%YOUSsi1%YOUSEsi1%YOUTHsi1!YOUVEsi1z",
 "ZEITGEIST%n1-:n2$-ZODIAC%q1.bd2/",
 0
};
/* END LEX */

#endif /* TM_NO_LEXICON */

/* ---- saying one word ------------------------------------------------------
   1. exact lookup: words from tm_set_words(), the hand-checked list, then
      the lexicon
   2. endings and un-: say the base word, then add the ending by its sound
      ("ruins" = ruin + Z, "passes" = pass + IH Z, "hoped" = hope + T)
   3. letter-to-sound rules, then stress by the shape of the word and weak
      (reduced) vowels in unstressed syllables
   tinmouth.js does the same steps in the same order. */
#define TM__WMAX 80
typedef struct tm__pr {
    char t[TM__WMAX][4];       /* phoneme tokens, e.g. "AE1", "N"        */
    short src[TM__WMAX];       /* letter each token came from (rules)    */
    int n;
} tm__pr;

static const char *const *tm__user = 0;

static void tm__pr_add(tm__pr *p, const char *s, int len, int src)
{
    if (len <= 0 || len > 3 || p->n >= TM__WMAX) return;
    memcpy(p->t[p->n], s, (size_t)len);
    p->t[p->n][len] = 0;
    p->src[p->n] = (short)src;
    p->n++;
}
static void tm__pr_cat(tm__pr *p, const tm__pr *q)
{
    int k;
    for (k = 0; k < q->n; k++) tm__pr_add(p, q->t[k], (int)strlen(q->t[k]), q->src[k]);
}
/* adds the space-separated tokens of s */
static void tm__pr_str(tm__pr *p, const char *s, int len, int src)
{
    int i = 0;
    while (i < len) {
        int s0;
        while (i < len && s[i] == ' ') i++;
        s0 = i;
        while (i < len && s[i] != ' ') i++;
        tm__pr_add(p, s + s0, i - s0, src);
    }
}
static int tm__teq(const char *tok, const char *name)    /* same phoneme, any stress */
{
    int l = (int)strlen(name);
    return strncmp(tok, name, (size_t)l) == 0 && (tok[l] == 0 || (tok[l] >= '0' && tok[l] <= '9'));
}

/* a word list entry "WORD=PH PH ..."; without stress marks the first full
   vowel is stressed */
static void tm__pr_entry(tm__pr *p, const char *s, int len)
{
    int k, has = 0, done = 0;
    p->n = 0;
    tm__pr_str(p, s, len, 0);
    for (k = 0; k < len; k++) if (s[k] >= '0' && s[k] <= '9') has = 1;
    if (has) return;
    for (k = 0; k < p->n; k++) {
        int full;
        if (!tm__is_vowel_tok(p->t[k], (int)strlen(p->t[k]))) continue;
        full = strcmp(p->t[k], "AX") != 0 && strcmp(p->t[k], "IX") != 0;
        p->t[k][2] = (char)((full && !done) ? '1' : '0'); p->t[k][3] = 0;
        if (full) done = 1;
    }
}

#ifndef TM_NO_LEXICON
/* Find a word in the lexicon. Entries are sorted, so the scan stops as soon
   as it passes the word. */
static int tm__lexfind(tm__pr *p, const char *w, int wl)
{
    int c = w[0] - 'A', k;
    if (c < 0 || c >= 26) return 0;
    for (k = tm__lexidx[c]; k < tm__lexidx[c + 1]; k++) {
        const char *e = tm__lex[k];
        while (*e) {
            const char *code = e, *end;
            int el, cmp;
            while (*code >= 'A' && *code <= 'Z') code++;
            end = code;
            while (*end && !(*end >= 'A' && *end <= 'Z')) end++;
            el = (int)(code - e);
            cmp = strncmp(e, w, (size_t)(el < wl ? el : wl));
            if (cmp == 0) cmp = el - wl;
            if (cmp > 0) return 0;
            if (cmp == 0) {
                if (!p) return 1;
                p->n = 0;
                for (; code < end; code++) {
                    const char *f = strchr(tm__lexcodes, *code);
                    const tm__ph *P;
                    char tok[4];
                    int tl;
                    if (!f || *code == 0) continue;
                    P = &tm__phon[f - tm__lexcodes];
                    tl = (int)strlen(P->name);
                    memcpy(tok, P->name, (size_t)tl);
                    if (code[1] >= '1' && code[1] <= '2') tok[tl++] = *++code;
                    else if (P->type <= TM_DIP) tok[tl++] = '0';
                    tm__pr_add(p, tok, tl, 0);
                }
                return 1;
            }
            e = end;
        }
    }
    return 0;
}
#else
static int tm__lexfind(tm__pr *p, const char *w, int wl) { (void)p; (void)w; (void)wl; return 0; }
#endif

static int tm__is_func(const char *w, int wl)
{
    const char *f = tm__func[0];
    while ((f = strchr(f, ' ')) != 0 && f[1]) {
        f++;
        if (strncmp(f, w, wl) == 0 && f[wl] == ' ') return 1;
    }
    return 0;
}

/* your word list: the part after "WORD=", or 0 */
static const char *tm__user_find(const char *w, int wl)
{
    int r, k;
    if (!tm__user || wl <= 0) return 0;
    for (r = 0; tm__user[r]; r++) {
        const char *e = tm__user[r];
        for (k = 0; k < wl && tm__upper((unsigned char)e[k]) == w[k]; k++) ;
        if (k == wl && e[wl] == '=') return e + wl + 1;
    }
    return 0;
}

static int tm__find_ph(const char *s, int n);
static void tm__pron(tm__pr *p, const char *w, int wl, int depth);

/* An entry of your list: phonemes ("M OW1 L AA0 K"), or a respelling in
   letters ("sored") when any part is not a phoneme name. */
static void tm__user_entry(tm__pr *p, const char *e)
{
    char b[128];
    int n = 0, i, ph = 1, nparts = 0, nlow = 0, marks, part;
    while (e[n] && n < 127) { b[n] = (char)tm__upper((unsigned char)e[n]); if (b[n] == '\t' || b[n] == '\r' || b[n] == '\n') b[n] = ' '; n++; }
    b[n] = 0;
    for (i = 0; i < n && ph;) {
        int s0, l;
        while (i < n && b[i] == ' ') i++;
        if (i >= n) break;
        s0 = i;
        while (i < n && b[i] != ' ') i++;
        l = i - s0;
        if (l >= 2 && b[i - 1] >= '0' && b[i - 1] <= '9') l--;
        if (tm__find_ph(b + s0, l) < 0) ph = 0;
    }
    if (ph) { tm__pr_entry(p, b, n); return; }
    /* one main stress: on the part written in capitals ("nek ro MAN ser"),
       else on the first part */
    for (i = 0; i < n;) {        /* parts with small letters; all of them? */
        int low = 0, s0;
        while (i < n && !tm__isl(b[i])) i++;
        s0 = i;
        while (i < n && tm__isl(b[i])) { if (e[i] >= 'a' && e[i] <= 'z') low = 1; i++; }
        if (i == s0) break;
        nparts++; nlow += low;
    }
    marks = nlow > 0 && nlow < nparts;
    p->n = 0;
    for (i = 0, part = 0; i < n; part++) {   /* depth 8: your list is not asked again */
        tm__pr q;
        int s0, low = 0, main, k;
        while (i < n && !tm__isl(b[i])) i++;
        s0 = i;
        while (i < n && tm__isl(b[i])) { if (e[i] >= 'a' && e[i] <= 'z') low = 1; i++; }
        if (i == s0) break;
        main = marks ? !low : part == 0;
        tm__pron(&q, b + s0, i - s0 > 64 ? 64 : i - s0, 8);
        for (k = 0; k < q.n && !main; k++) { int l = (int)strlen(q.t[k]); if (q.t[k][l - 1] == '1') q.t[k][l - 1] = '2'; }
        tm__pr_cat(p, &q);
    }
}

/* the built-in lists */
static int tm__builtin(tm__pr *p, const char *w, int wl)
{
    int r;
    if (wl <= 0) return 0;
    for (r = 0; tm__dict[r]; r++) {
        const char *e = tm__dict[r];
        if (strncmp(e, w, wl) == 0 && e[wl] == '=') { if (p) tm__pr_entry(p, e + wl + 1, (int)strlen(e + wl + 1)); return 1; }
    }
    return tm__lexfind(p, w, wl);
}

/* Exact lookup; p may be 0 to only ask whether the word is listed. */
static int tm__lookup(tm__pr *p, const char *w, int wl)
{
    const char *u = tm__user_find(w, wl);
    if (u) { if (p) tm__user_entry(p, u); return 1; }
    return tm__builtin(p, w, wl);
}

/* letter-to-sound rules */
static void tm__rules_pr(tm__pr *p, const char *w, int wl)
{
    char t[72];
    int i, r, n = wl + 2;
    p->n = 0;
    t[0] = ' '; memcpy(t + 1, w, (size_t)wl); t[wl + 1] = ' '; t[wl + 2] = 0;
    for (i = 1; i < n - 1;) {
        int hit = 0;
        for (r = 0; tm__rules[r]; r++) {
            const char *R = tm__rules[r], *p1 = strchr(R, '|'), *p2, *eq;
            int ml;
            if (p1[1] != t[i]) continue;
            p2 = strchr(p1 + 1, '|'); eq = strchr(p2 + 1, '=');
            ml = (int)(p2 - p1 - 1);
            if (strncmp(t + i, p1 + 1, ml) != 0) continue;
            if (!tm__rmatch(p2 + 1, (int)(eq - p2 - 1), t, n, i + ml)) continue;
            if (!tm__lmatch(R, (int)(p1 - R), t, i - 1)) continue;
            tm__pr_str(p, eq + 1, (int)strlen(eq + 1), i - 1);
            i += ml; hit = 1; break;
        }
        if (!hit) i++;
    }
}

static int tm__ends(const char *w, int wl, const char *e) { int l = (int)strlen(e); return wl >= l && strncmp(w + wl - l, e, (size_t)l) == 0; }
static int tm__starts(const char *w, int wl, const char *e) { int l = (int)strlen(e); return wl >= l && strncmp(w, e, (size_t)l) == 0; }

/* endings that put the stress on the syllable before them, with the number
   of syllables in the ending: "-ity" has two (im-mor-TAL-i-ty) */
static const char *const tm__stress_before[] = { "ITY2", "ETY2", "TION1", "SION1", "CION1", "CIAN1", "TIAN1", "SIAN1",
 "CIAL1", "TIAL1", "CIOUS1", "TIOUS1", "ICAL2", "ICS1", "IC1", "IAN2", "IAL2", "IOUS2", "EOUS2", "UOUS2", "IFY2",
 "ITIS2", "ION2", "IUM2", "IA2", "IAC2", "ITUDE2", "ULAR2", "ITAL2", "ITOR2", "IBLE2", "IENT2", "IENCE2", 0 };
/* endings that carry the stress on their first syllable */
static const char *const tm__stress_on[] = { "OLOGY3", "OLOGIST3", "OGRAPHY4", "OMETRY3", "OTOMY3", "OTOMIST3",
 "ONOMY3", "EER1", "EE1", "OON1", "ESE1", "ETTE1", "IQUE1", "ESQUE1", "AIRE1", "ADE1", "OIR1", 0 };
/* prefixes that are usually unstressed before a stressed root */
static const char *const tm__weak_prefix[] = { "COM", "CON", "DIS", "MIS", "SUB", "SUR", "AB", "AD", "AP", "AS", "BE",
 "DE", "EN", "EX", "IM", "IN", "OB", "RE", 0 };
/* endings that make a weak last syllable ("en-try", not "en-TRY") */
static const char *const tm__weak_end[] = { "Y", "ER", "LE", "OW", "EL", "ET", "ING", "AL", "AR", "ON", "OR", "EN",
 "IC", "US", "ICE", 0 };

static int tm__in_list(const char *w, int wl, const char *const *list, int at_end)
{
    int k;
    (void)at_end;
    for (k = 0; list[k]; k++) if (tm__ends(w, wl, list[k])) return 1;
    return 0;
}

static void tm__stress_rules(tm__pr *p, const char *w, int wl)
{
    static const char *const tense = "IY EY AY OY AW OW UW ";
    int V[TM__WMAX], n = 0, k, v, pos = -1, nb = 0, no = 0;
    char ph[TM__WMAX][3];
    for (k = 0; k < p->n; k++) { memcpy(ph[k], p->t[k], 3); ph[k][2] = 0; }
    for (k = 0; k < p->n; k++) if (tm__is_vowel_tok(p->t[k], (int)strlen(p->t[k]))) V[n++] = k;
    if (!n) return;
    if (n == 1) pos = 0;
    while (tm__stress_before[nb]) nb++;
    while (tm__stress_on[no]) no++;
    for (k = 0; k < nb + no && pos < 0; k++) {
        int on = k >= nb;
        const char *e = on ? tm__stress_on[k - nb] : tm__stress_before[k];
        int el = (int)strlen(e) - 1, syl = e[el] - '0';
        if (wl >= el && strncmp(w + wl - el, e, (size_t)el) == 0 && wl > el + 1 && n > syl) pos = on ? n - syl : n - 1 - syl;
    }
    if (pos < 0) {
        int lo = 0, m;
        for (k = 0; tm__weak_prefix[k]; k++) {
            const char *pf = tm__weak_prefix[k];
            int pl = (int)strlen(pf);
            if (tm__starts(w, wl, pf) && wl >= pl + 3) {
                int f = -1;
                for (v = 0; v < n; v++) if (p->src[V[v]] >= pl) { f = v; break; }
                if (f > 0 || (f == 0 && !tm__isv(pf[0]))) lo = f > 0 ? f : 0;
                break;
            }
        }
        if (lo > 0 && lo == n - 1 && tm__in_list(w, wl, tm__weak_end, 1)) lo = 0;
        m = n - lo;
        if (m <= 2) pos = lo;
        else {
            int pen = V[n - 2], cons = V[n - 1] - pen - 1, t2 = 0;
            for (k = 0; tense[k]; k += 3) if (tense[k] == ph[pen][0] && tense[k + 1] == ph[pen][1]) t2 = 1;
            pos = (t2 || cons >= 2) ? n - 2 : n - 3;
        }
    }
    if (pos < 0) pos = 0;
    if ((strcmp(ph[V[pos]], "AX") == 0 || strcmp(ph[V[pos]], "IX") == 0) && pos + 1 < n) pos++;
    for (v = 0; v < n; v++) {
        int i = V[v], last = v == n - 1;
        char t[3], d = '0';
        const char *next = i + 1 < p->n ? ph[i + 1] : "";
        memcpy(t, ph[i], 3);
        if (v == pos) d = '1';
        else if (v < pos) {
            if (pos - v >= 2 && (v == 0 || pos - v == 2)) {
                /* a light stress needs a full vowel: "rec-ol-LEC-tion" */
                if (!strcmp(t, "IX")) strcpy(t, "EH");
                if (strcmp(t, "AX")) d = '2';
            }
            else if (!strcmp(t, "AE") || !strcmp(t, "EH") || !strcmp(t, "AA") || !strcmp(t, "AH") || !strcmp(t, "UH")) strcpy(t, "AX");
        } else if (!strcmp(t, "AE")) {
            if (!strcmp(next, "N") || !strcmp(next, "L") || !strcmp(next, "M") || !strcmp(next, "R") || tm__ends(w, wl, "ACE")) strcpy(t, "AX");
            else if (last) d = '2';
        } else if (!strcmp(t, "EY") && last && tm__ends(w, wl, "ACE")) strcpy(t, "AX");
        else if (!strcmp(t, "EH") || !strcmp(t, "AA") || !strcmp(t, "AH") || !strcmp(t, "UH")) strcpy(t, "AX");
        else if (!strcmp(t, "AO") && !strcmp(next, "R") && last && (tm__ends(w, wl, "OR") || tm__ends(w, wl, "OUR"))) {
            strcpy(t, "ER"); p->t[i + 1][0] = 0;          /* "actor", not "workforce" */
        }
        p->t[i][0] = t[0]; p->t[i][1] = t[1]; p->t[i][2] = d; p->t[i][3] = 0;
    }
    for (k = v = 0; k < p->n; k++) if (p->t[k][0]) { if (v != k) { memcpy(p->t[v], p->t[k], 4); p->src[v] = p->src[k]; } v++; }
    p->n = v;
}

/* add an ending by sound: kind 'S' (s/es), 'D' (ed) or 0 with tokens in add */
static void tm__attach(tm__pr *p, int kind, const char *add)
{
    static const char *const sib[] = { "S", "Z", "SH", "ZH", "CH", "JH", 0 };
    static const char *const vl[] = { "P", "T", "K", "F", "TH", "S", "SH", "CH", 0 };
    char last[3] = { 0, 0, 0 };
    int k, is_sib = 0, is_vl = 0;
    if (p->n) { last[0] = p->t[p->n - 1][0]; last[1] = p->t[p->n - 1][1]; if (last[1] >= '0' && last[1] <= '9') last[1] = 0; }
    for (k = 0; sib[k]; k++) if (!strcmp(last, sib[k])) is_sib = 1;
    for (k = 0; vl[k]; k++) if (!strcmp(last, vl[k])) is_vl = 1;
    if (kind == 'S') {
        if (is_sib) tm__pr_str(p, "IH0 Z", 5, 0); else if (is_vl) tm__pr_add(p, "S", 1, 0); else tm__pr_add(p, "Z", 1, 0);
    } else if (kind == 'D') {
        if (!strcmp(last, "T") || !strcmp(last, "D")) tm__pr_str(p, "IH0 D", 5, 0);
        else if (is_vl) tm__pr_add(p, "T", 1, 0); else tm__pr_add(p, "D", 1, 0);
    } else {
        const char *sp = strchr(add, ' ');
        int l0 = sp ? (int)(sp - add) : (int)strlen(add);
        /* "really": one L */
        if (last[0] && (int)strlen(last) == l0 && strncmp(add, last, (size_t)l0) == 0 && !tm__is_vowel_tok(last, (int)strlen(last)))
            add += l0;
        tm__pr_str(p, add, (int)strlen(add), 0);
    }
}

static int tm__has_vowel(const char *w, int wl) { int k; for (k = 0; k < wl; k++) if (tm__isv(w[k])) return 1; return 0; }
static int tm__vgroups(const char *w, int wl)
{
    int k, g = 0;
    for (k = 0; k < wl; k++) if (tm__isv(w[k]) && (k == 0 || !tm__isv(w[k - 1]))) g++;
    return g;
}
/* Does the stem left after taking off -ed or -ing need its silent e back?
   English drops the e before these endings, and the spelling usually shows
   it: a soft c or g (danced, changed), s or z (used, realized), v, j or u
   (loved, argued), consonant + l or r (troubled, centred), one short
   syllable that was not doubled (hoped, not hopped), and endings like
   -ate, -ide, -ude, -ire (created, decided, included). */
static int tm__needs_e(const char *b, int L)
{
    static const char *const vc = "AT AD ID UD UT IR AR UR IB UM OD AK OK IK UK IZ ";
    int c1, c2, c3, c4, k;
    if (L < 2) return 0;
    c1 = b[L - 1]; c2 = b[L - 2]; c3 = L >= 3 ? b[L - 3] : 0; c4 = L >= 4 ? b[L - 4] : 0;
    if (c1 == c2) return 0;
    if (c1 == 'C') return 1;
    if (c1 == 'G') {
        if (c2 != 'N') return 1;
        return tm__ends(b, L, "CHANG") || tm__ends(b, L, "RANG") || tm__ends(b, L, "ENG") || tm__ends(b, L, "UNG");
    }
    if (c1 == 'S' || c1 == 'Z' || c1 == 'V' || c1 == 'J') return 1;
    if (c1 == 'U') return tm__isc(c2);
    if ((c1 == 'L' && strchr("BTDKGPFZC", c2)) || (c1 == 'R' && strchr("TCBDGP", c2) && tm__isc(c3))) return 1;
    if (tm__ends(b, L, "IAT") || tm__ends(b, L, "UAT") || tm__ends(b, L, "CREAT")) return 1;
    if (tm__isc(c1) && !strchr("WXY", c1) && tm__isv(c2) && !tm__isv(c3)) {
        if (tm__vgroups(b, L) == 1) return 1;
        for (k = 0; vc[k]; k += 3) if (vc[k] == c2 && vc[k + 1] == c1) return 1;
        if (c2 == 'O' && c1 == 'R' && tm__isc(c3) && tm__isc(c4)) return 1;
    }
    return 0;
}

static void tm__pron(tm__pr *p, const char *w, int wl, int depth);

/* say base b (with + 'E' or minus its last letter as asked), then the ending */
static void tm__say_base(tm__pr *p, const char *b, int bl, int depth)
{
    tm__pron(p, b, bl, depth + 1);
}

/* the first of these spellings that is listed: b, b+"E", b minus its last letter */
static int tm__pick(char *out, const char *b, int bl, const char *order)
{
    int k;
    for (k = 0; order[k]; k++) {
        int l = bl;
        memcpy(out, b, (size_t)bl);
        if (order[k] == 'e') out[l++] = 'E';
        else if (order[k] == '-') { if (bl < 3 || b[bl - 1] != b[bl - 2]) continue; l--; }
        if (tm__lookup(0, out, l)) return l;
    }
    return 0;
}

/* The base of a word with -ed, -ing, -er or -est taken off (stem b, bl
   letters): "stopped" stop, "passed" pass, "added" add, "hoped" hope,
   "opened" open. Writes it to out and returns its length; with
   listed_only, returns 0 unless the base is in a word list. */
static int tm__stem_base(char *out, const char *b, int bl, int listed_only)
{
    int dbl = bl > 2 && b[bl - 1] == b[bl - 2] && tm__isc(b[bl - 1]), l = -1;
    memcpy(out, b, (size_t)bl);
    /* a listed longer word wins over the spelling cue: "focused" is focus */
    if (!dbl && tm__vgroups(b, bl) >= 2 && tm__lookup(0, b, bl)) {
        out[bl] = 'E';
        if (!tm__lookup(0, out, bl + 1)) return bl;
    }
    if (dbl) l = (strchr("LSFZ", b[bl - 1]) || bl == 3) ? bl : bl - 1;
    else if (tm__needs_e(b, bl)) { out[bl] = 'E'; l = bl + 1; }
    if (l >= 0) return !listed_only || tm__lookup(0, out, l) ? l : 0;
    l = tm__pick(out, b, bl, ".e");
    if (l || listed_only) return l;
    memcpy(out, b, (size_t)bl);
    return bl;
}

/* is w, or the base it is built on, in one of the word lists? */
static int tm__known(const char *w, int wl)
{
    static const char *const E[] = { "S", "ED", "ING", "ER", "LY", "FUL", "NESS", "MENT", 0 };
    char b[72];
    int k;
    if (tm__lookup(0, w, wl)) return 1;
    for (k = 0; E[k]; k++) {
        int el = (int)strlen(E[k]), bl = wl - el;
        if (!tm__ends(w, wl, E[k]) || wl < el + 3) continue;
        if (tm__pick(b, w, bl, ".e-")) return 1;
    }
    return 0;
}

static int tm__morph(tm__pr *p, const char *w, int L, int depth)
{
    static const char *const endw[] = { "NESS", "FUL", "LESS", "MENT", "LY", 0 };
    static const char *const endp[] = { "N AX0 S", "F AX0 L", "L AX0 S", "M AX0 N T", "L IY0", 0 };
    char b[72];
    int bl, k;
    if (L >= 4 && (tm__ends(w, L, "IES") || tm__ends(w, L, "IED"))) {
        memcpy(b, w, (size_t)(L - 3)); b[L - 3] = 'Y';
        tm__say_base(p, b, L - 2, depth); tm__attach(p, w[L - 1] == 'S' ? 'S' : 'D', 0); return 1;
    }
    if (L >= 6 && tm__ends(w, L, "IEST")) {
        memcpy(b, w, (size_t)(L - 4)); b[L - 4] = 'Y';
        tm__say_base(p, b, L - 3, depth); tm__attach(p, 0, "AX0 S T"); return 1;
    }
    if (L >= 5 && tm__ends(w, L, "IER")) {
        memcpy(b, w, (size_t)(L - 3)); b[L - 3] = 'Y';
        if (tm__lookup(0, b, L - 2)) { tm__say_base(p, b, L - 2, depth); tm__attach(p, 0, "ER0"); return 1; }
    }
    if (L >= 4 && (tm__ends(w, L, "SSES") || tm__ends(w, L, "XES") || tm__ends(w, L, "ZZES") || tm__ends(w, L, "CHES") || tm__ends(w, L, "SHES"))) {
        tm__say_base(p, w, L - 2, depth); tm__attach(p, 'S', 0); return 1;
    }
    /* "heroes" hero, "shoes" shoe; "alas", "chaos" are not plurals */
    if (L >= 4 && w[L - 1] == 'S' && !tm__ends(w, L, "SS") && !tm__ends(w, L, "US") && !tm__ends(w, L, "IS") &&
        ((w[L - 2] != 'A' && w[L - 2] != 'O') || tm__known(w, L - 1) || (w[L - 2] == 'A' && tm__vgroups(w, L - 1) >= 3))) {
        bl = tm__ends(w, L, "OES") && !tm__lookup(0, w, L - 1) ? L - 2 : L - 1;
        tm__say_base(p, w, bl, depth); tm__attach(p, 'S', 0); return 1;
    }
    if (L >= 5 && tm__ends(w, L, "ED") && !tm__ends(w, L, "EED") && tm__has_vowel(w, L - 2)) {
        bl = tm__stem_base(b, w, L - 2, 0);
        tm__say_base(p, b, bl, depth); tm__attach(p, 'D', 0); return 1;
    }
    if (L >= 5 && tm__ends(w, L, "ING") && tm__has_vowel(w, L - 3)) {
        int sl = L - 3;
        bl = tm__stem_base(b, w, sl, 0);
        tm__say_base(p, b, bl, depth);
        /* "rattling", "weakling": the "-le" loses its vowel */
        if (bl == sl + 1 && b[sl] == 'E' && sl >= 2 && w[sl - 1] == 'L' && !tm__isv(w[sl - 2]) && w[sl - 2] != 'L' &&
            p->n >= 2 && !strcmp(p->t[p->n - 2], "AX0") && !strcmp(p->t[p->n - 1], "L")) {
            memcpy(p->t[p->n - 2], "L", 2); p->n--;
        }
        tm__attach(p, 0, "IH0 NG"); return 1;
    }
    for (k = 0; endw[k]; k++) {
        int el = (int)strlen(endw[k]);
        if (L >= el + 3 && tm__ends(w, L, endw[k])) {
            bl = L - el; memcpy(b, w, (size_t)bl);
            if (k == 4 && (bl < 4 || !(tm__isc(b[bl - 1]) || b[bl - 1] == 'E'))) continue;
            if (k == 4 && (b[bl - 1] == 'B' || b[bl - 1] == 'P')) {      /* "humbly" = humble + ly */
                b[bl] = 'L'; b[bl + 1] = 'E';
                tm__say_base(p, b, bl + 2, depth);
                if (p->n && tm__teq(p->t[p->n - 1], "L")) p->n = p->n >= 2 ? p->n - 2 : 0;
                tm__attach(p, 0, "L IY0"); return 1;
            }
            if (b[bl - 1] == 'I') b[bl - 1] = 'Y';                        /* "happily" */
            tm__say_base(p, b, bl, depth); tm__attach(p, 0, endp[k]); return 1;
        }
    }
    if (L >= 6 && tm__starts(w, L, "UN") && tm__has_vowel(w + 2, L - 2) &&
        (tm__isc(w[2]) ? !tm__starts(w, L, "UNDER") : tm__known(w + 2, L - 2))) {
        tm__pr rest;
        p->n = 0; tm__pr_str(p, "AH2 N", 5, 0);
        tm__pron(&rest, w + 2, L - 2, depth + 1);
        tm__pr_cat(p, &rest);
        return 1;
    }
    if (L >= 6 && (tm__ends(w, L, "ER") || tm__ends(w, L, "EST"))) {
        int es = tm__ends(w, L, "ER") ? 2 : 3;
        bl = tm__stem_base(b, w, L - es, 1);
        if (bl) {
            tm__say_base(p, b, bl, depth);
            if (p->n && tm__teq(p->t[p->n - 1], "NG") &&
                ((bl == 4 && !strncmp(b, "LONG", 4)) || (bl == 6 && !strncmp(b, "STRONG", 6)) || (bl == 5 && !strncmp(b, "YOUNG", 5))))
                tm__pr_add(p, "G", 1, 0);
            tm__attach(p, 0, es == 2 ? "ER0" : "AX0 S T");
            return 1;
        }
    }
    return 0;
}

/* "footpad" = foot + pad: two parts, one of them a listed word; the second
   part keeps only a light stress */
static int tm__compound(tm__pr *p, const char *w, int wl, int depth)
{
    int k, j;
    for (k = wl - 3; k >= 3; k--) {
        const char *b = w + k;
        int bl = wl - k, la, lb;
        tm__pr q;
        if (!tm__has_vowel(w, k) || !tm__has_vowel(b, bl) || !tm__isc(b[0])) continue;
        la = tm__lookup(0, w, k) && !tm__is_func(w, k);
        lb = tm__lookup(0, b, bl) && !tm__is_func(b, bl);
        /* with only one part listed, that part must not be a plural ("graves"
           + tone) and the other must end like a word ("trea" + son) */
        if (!(la && lb)) {
            const char *lp = la ? w : b, *up = la ? b : w;
            int ll = la ? k : bl, ul = la ? bl : k;
            if (!(la || lb) || k < 4 || bl < 3) continue;
            if (ll >= 2 && lp[ll - 1] == 'S' && lp[ll - 2] != 'S') continue;
            if (!(tm__isc(up[ul - 1]) || up[ul - 1] == 'E')) continue;
            if (!tm__has_vowel(up, up[ul - 1] == 'E' ? ul - 1 : ul)) continue;
        }
        tm__pron(p, w, k, depth + 1);
        tm__pron(&q, b, bl, depth + 1);
        for (j = 0; j < q.n; j++) { int l = (int)strlen(q.t[j]); if (l && q.t[j][l - 1] == '1') q.t[j][l - 1] = '2'; }
        tm__pr_cat(p, &q);
        return 1;
    }
    return 0;
}

static void tm__pron(tm__pr *p, const char *w, int wl, int depth)
{
    const char *u;
    p->n = 0;
    if (!(depth & 8) && (u = tm__user_find(w, wl)) != 0) { tm__user_entry(p, u); return; }
    if (tm__builtin(p, w, wl)) return;
    if ((depth & 7) < 3) {
        if (tm__morph(p, w, wl, depth)) return;
        p->n = 0;
        if (tm__compound(p, w, wl, depth)) return;
    }
    tm__rules_pr(p, w, wl);
    tm__stress_rules(p, w, wl);
}

/* Convert one upper-case word to phonemes and append them. */
static void tm__word(tm__out *o, const char *w, int wl)
{
    tm__pr p;
    int k, func;
    if (wl > 64) wl = 64;
    func = tm__is_func(w, wl);
    tm__pron(&p, w, wl, 0);
    for (k = 0; k < p.n; k++) {
        int l = (int)strlen(p.t[k]);
        if (func && l == 3 && (p.t[k][2] == '1' || p.t[k][2] == '2')) p.t[k][2] = '0';
        tm__cat(o, p.t[k], l);
    }
}

void tm_set_words(const char *const *list) { tm__user = list; }

static void tm__words(tm__out *o, const char *s)    /* space-separated words */
{
    while (*s) {
        int l = 0;
        while (*s == ' ') s++;
        while (s[l] && s[l] != ' ') l++;
        if (l) tm__word(o, s, l);
        s += l;
    }
}
static void tm__wordz(tm__out *o, const char *w) { tm__word(o, w, (int)strlen(w)); }

/* ordinals: "first" .. "twelfth" are their own words; the rest add "-th"
   to the number ("seventh", "twentieth") */
static const char *const tm__ordinal[] = { "ONE=F ER1 S T", "TWO=S EH1 K AX0 N D", "THREE=TH ER1 D",
 "FIVE=F IH1 F TH", "EIGHT=EY1 T TH", "NINE=N AY1 N TH", "TWELVE=T W EH1 L F TH", 0 };

static void tm__numword(tm__out *o, const char *w, int ord)
{
    int k, l = (int)strlen(w);
    if (ord) {
        for (k = 0; tm__ordinal[k]; k++) {
            const char *e = tm__ordinal[k];
            if (strncmp(e, w, (size_t)l) == 0 && e[l] == '=') { tm__cat(o, e + l + 1, (int)strlen(e + l + 1)); return; }
        }
    }
    tm__word(o, w, l);
    if (ord) { if (w[l - 1] == 'Y') tm__cat(o, "IH0", 3); tm__cat(o, "TH", 2); }
}

/* 0 .. 4294967295; ord: "twenty-second" instead of "twenty-two" */
static void tm__number(tm__out *o, unsigned long n, int ord)
{
    static const unsigned long big[3] = { 1000000000UL, 1000000UL, 1000UL };
    static const char *const bign[3] = { "BILLION", "MILLION", "THOUSAND" };
    int i;
    if (n == 0) { tm__numword(o, "ZERO", ord); return; }
    for (i = 0; i < 3; i++) {
        if (n >= big[i]) {
            tm__number(o, n / big[i], 0);
            n %= big[i];
            tm__numword(o, bign[i], ord && !n);
            if (!n) return;
        }
    }
    if (n >= 100) {
        tm__numword(o, tm__ones[n / 100], 0);
        n %= 100;
        tm__numword(o, "HUNDRED", ord && !n);
        if (!n) return;
    }
    if (n >= 20) {
        const char *t = tm__tens[n / 10];
        n %= 10;
        tm__numword(o, t, ord && !n);
        if (!n) return;
    }
    tm__numword(o, tm__ones[n], ord);
}

/* ---- reading text --------------------------------------------------------
   Text is UTF-8. Curly quotes become straight ones, long dashes a comma,
   "..." (one character) three dots, and accented Latin letters their plain
   letter. "e" with an acute accent is kept as \1 (capital: \2) so that a
   final one can be said "ay" ("cafe"). Bytes that are not UTF-8 are read as
   Windows-1252 (Latin-1), as Windows command lines and old files often are. */
static const char tm__lat[] =    /* U+00C0..U+017F; '-' = nothing, digit = tm__latx */
 "AAAAAA1CEEEEIIIIDNOOOOO-OUUUUY35aaaaaa2ceeeeiiiidnooooo-ouuuuy4y"
 "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi67JjKkkLlLlLlLlLlNnNnNnnNnOoOoOo89RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static const char *const tm__latx[] = { "AE", "ae", "TH", "th", "ss", "IJ", "ij", "OE", "oe" };

static void tm__fold(unsigned long cp, char *q)    /* writes 0..3 characters */
{
    const char *s = "";
    char one[2];
    one[1] = 0;
    if (cp < 0x20) s = " ";
    else if (cp < 0x80) { one[0] = (char)cp; s = one; }
    else if (cp == 0xE9) s = "\1";
    else if (cp == 0xC9) s = "\2";
    else if (cp >= 0xC0 && cp < 0x180) {
        int c = tm__lat[cp - 0xC0];
        if (c >= '1' && c <= '9') s = tm__latx[c - '1'];
        else if (c != '-') { one[0] = (char)c; s = one; }
    }
    else if (cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F || cp == 0x3000) s = " ";
    else if ((cp >= 0x2018 && cp <= 0x201B) || cp == 0x2032 || cp == 0x2BC) s = "'";
    else if ((cp >= 0x201C && cp <= 0x201F) || cp == 0x2033 || cp == 0xAB || cp == 0xBB) s = "\"";
    else if (cp == 0x2010 || cp == 0x2011 || cp == 0x2212) s = "-";
    else if ((cp >= 0x2012 && cp <= 0x2015) || cp == 0x2E3A || cp == 0x2E3B) s = ",";
    else if (cp == 0x2026) s = "...";
    else if (cp >= 0xFF01 && cp <= 0xFF5E) { one[0] = (char)(cp - 0xFEE0); s = one; }
    strcpy(q, s);
}

/* reads the folded text one character at a time; copy it to look ahead */
typedef struct tm__rd { const unsigned char *p; char q[4]; int qi, prev; } tm__rd;

static int tm__get(tm__rd *r)
{
    while (!r->q[r->qi]) {
        unsigned long cp;
        int c = *r->p, n, k;
        if (!c) return 0;
        n = c < 0x80 ? 0 : c >= 0xF8 ? -1 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
        cp = n > 0 ? (unsigned long)(c & (0x3F >> n)) : (unsigned long)c;
        for (k = 1; k <= n; k++) {
            if ((r->p[k] & 0xC0) != 0x80) break;
            cp = (cp << 6) | (unsigned long)(r->p[k] & 0x3F);
        }
        if (n < 0 || k <= n) {        /* not UTF-8: read the byte as Windows-1252 */
            static const unsigned short w1252[32] = { 0, 0, 0, 0, 0, 0x2026, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0x2018, 0x2019, 0x201C, 0x201D, 0, 0x2013, 0x2014, 0, 0, 0, 0, 0, 0, 0, 0 };
            cp = c < 0xA0 ? (w1252[c - 0x80] ? w1252[c - 0x80] : 0xFFFF) : (unsigned long)c;
            n = 0;
        }
        r->p += n + 1;
        tm__fold(cp, r->q);
        r->qi = 0;
    }
    return (unsigned char)r->q[r->qi++];
}
static int tm__pk(const tm__rd *r, int k)          /* k-th character ahead */
{
    tm__rd t = *r;
    int c = 0;
    while (k-- >= 0) if (!(c = tm__get(&t))) break;
    return c;
}
static int tm__adv(tm__rd *r) { int c = tm__get(r); if (c) r->prev = c; return c; }
static int tm__isd(int c) { return c >= '0' && c <= '9'; }
static int tm__islet(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == 1 || c == 2; }

static const char *const tm__letter_say[26] = { "EY*", "B IY*", "S IY*", "D IY*", "IY*", "EH* F", "JH IY*",
 "EY* CH", "AY*", "JH EY*", "K EY*", "EH* L", "EH* M", "EH* N", "OW*", "P IY*", "K Y UW*", "AA* R", "EH* S",
 "T IY*", "Y UW*", "V IY*", "D AH* B AX0 L Y UW0", "EH* K S", "W AY*", "Z IY*" };
/* "^": only when capitalized ("Dr", not "dr") */
static const char *const tm__abbr[] = { "^DR=DOCTOR", "^MR=MISTER", "^MRS=MISSES", "^MS=MIZ", "^JR=JUNIOR",
 "^SR=SENIOR", "^MT=MOUNT", "^ST=", "VS=VERSUS", "ETC=ET CETERA", "LV=LEVEL", "LVL=LEVEL", 0 };
/* contractions whose letters spell another word ("we'll", "well") */
static const char *const tm__contr[] = { "WE'LL=W IY1 L", "HE'LL=HH IY1 L", "SHE'LL=SH IY1 L", "I'LL=AY1 L",
 "WE'D=W IY1 D", "HE'D=HH IY1 D", "SHE'D=SH IY1 D", "I'D=AY1 D", "WE'RE=W IY1 R", "IT'D=IH1 T AX0 D",
 "THAT'LL=DH AE1 T AX0 L", "THAT'D=DH AE1 T AX0 D", "THEY'RE=DH EH1 R", "WOULD'VE=W UH1 D AX0 V",
 "COULD'VE=K UH1 D AX0 V", "SHOULD'VE=SH UH1 D AX0 V", "THERE'LL=DH EH1 R AX0 L", "WHAT'LL=W AH1 T AX0 L", 0 };
static const char tm__not_spelled[] = " HM HMM MM MMM SH SHH PST PSST TSK BRR GRR GRRR ZZZ PFFT HMPH NTH ";
static const char tm__symbols[] = "%&+=@#";
static const char *const tm__symbol_words[] = { "PERCENT", "AND", "PLUS", "EQUALS", "AT", "NUMBER" };

/* tokens of s, with every stress digit set to 0 */
static void tm__cat_weak(tm__out *o, const char *s)
{
    while (*s) {
        char t[8];
        int l = 0;
        while (*s == ' ') s++;
        while (s[l] && s[l] != ' ' && l < 7) { t[l] = s[l]; l++; }
        s += l;
        if (l && (t[l - 1] == '1' || t[l - 1] == '2')) t[l - 1] = '0';
        tm__cat(o, t, l);
    }
}

/* a word in capitals with no vowel ("HP", "NPCs") is spelled out */
static void tm__spell(tm__out *o, const char *w, int n, int plural)
{
    int k, L;
    for (k = 0; k < n; k++) {
        const char *s = tm__letter_say[w[k] - 'A'];
        char b[24];
        int l = 0;
        for (; *s && l < 23; s++) b[l++] = *s == '*' ? (k == n - 1 ? '1' : '2') : *s;
        tm__cat(o, b, l);
    }
    if (!plural) return;
    L = w[n - 1];
    if (L == 'S' || L == 'X' || L == 'H') tm__cat(o, "IH0 Z", 5);
    else tm__cat(o, L == 'F' ? "S" : "Z", 1);
}

static void tm__read_word(tm__out *o, tm__rd *r)
{
    char w[72];
    int wl = 0, lower = 0, lastlow = 0, acute = 0, apos = -1, c, k, j, n, plural;
    c = tm__pk(r, 0);
    {
        int cap0 = (c >= 'A' && c <= 'Z') || c == 2;
        for (;;) {
            c = tm__pk(r, 0);
            if (c == '\'') { apos = wl; tm__adv(r); continue; }
            if (!tm__islet(c)) break;
            tm__adv(r);
            if (wl < 64) {
                w[wl++] = (char)((c == 1 || c == 2) ? 'E' : tm__upper(c));
                lastlow = (c >= 'a' && c <= 'z') || c == 1;
                lower += lastlow;
                acute = c == 1 || c == 2;
            }
        }
        w[wl] = 0;
        if (apos > 0 && apos < wl) {                 /* said like a small word: no accent */
            for (k = 0; tm__contr[k]; k++) {
                const char *e = tm__contr[k];
                if (strncmp(e, w, (size_t)apos) || e[apos] != '\'' || strncmp(e + apos + 1, w + apos, (size_t)(wl - apos))
                    || e[wl + 1] != '=') continue;
                tm__cat_weak(o, e + wl + 2);
                return;
            }
        }
        if (!tm__user_find(w, wl)) {
            if (wl == 2 && w[0] == 'N' && w[1] == 'O' && tm__pk(r, 0) == '.') {   /* "No. 5" */
                for (j = 1; tm__pk(r, j) == ' '; j++) {}
                if (tm__isd(tm__pk(r, j))) { tm__wordz(o, "NUMBER"); tm__adv(r); return; }
            }
            for (k = 0; tm__abbr[k]; k++) {
                const char *e = tm__abbr[k];
                int need = e[0] == '^';
                if (need) e++;
                if (strncmp(e, w, (size_t)wl) || e[wl] != '=' || (need && !cap0)) continue;
                e += wl + 1;
                if (wl == 2 && w[0] == 'S' && w[1] == 'T') {     /* "St. Paul", "Baker St." */
                    j = tm__pk(r, 0) == '.' ? 1 : 0;
                    while (tm__pk(r, j) == ' ') j++;
                    c = tm__pk(r, j);
                    e = ((c >= 'A' && c <= 'Z') || c == 2) ? "SAINT" : "STREET";
                }
                tm__words(o, e);
                if (tm__pk(r, 0) == '.' && strcmp(w, "ETC")) tm__adv(r);
                return;
            }
            plural = wl >= 3 && w[wl - 1] == 'S' &&
                (apos == wl - 1 ? (lower == 0 || (lower == 1 && lastlow)) : (lower == 1 && lastlow));
            n = plural ? wl - 1 : wl;
            if (wl == 1 && w[0] != 'A' && w[0] != 'I') { tm__spell(o, w, 1, 0); return; }   /* "Plan B", "R&D" */
            if ((lower == 0 || plural) && n >= 2 && !tm__lookup(0, w, wl)) {
                int vow = 0;
                const char *f = tm__not_spelled;
                for (k = 0; k < n; k++) if (tm__isv(w[k])) vow = 1;
                for (k = 2; k < wl; k++) if (w[k] == w[k - 1] && w[k] == w[k - 2]) vow = 1;   /* "HMMM", "ZZZZ" */
                while (!vow && (f = strchr(f, ' ')) != 0 && f[1]) {
                    f++;
                    if (strncmp(f, w, (size_t)wl) == 0 && f[wl] == ' ') vow = 1;
                }
                if (!vow) { tm__spell(o, w, n, plural); return; }
            }
            if (acute && wl >= 3 && !tm__lookup(0, w, wl)) {        /* "cafe" */
                tm__pr p;
                tm__pron(&p, w, wl - 1, 0);
                for (k = 0; k < p.n; k++) {
                    int l = (int)strlen(p.t[k]);
                    if (p.t[k][l - 1] == '1') p.t[k][l - 1] = '2';
                    tm__cat(o, p.t[k], l);
                }
                tm__cat(o, "EY1", 3);
                return;
            }
        }
    }
    tm__word(o, w, wl);
}

/* "1,250", "2.5", "22nd", "$3.50" */
static void tm__read_number(tm__out *o, tm__rd *r, int money)
{
    int nd = 0, k, dec, ord = 0;
    unsigned long v = 0;
    while (tm__isd(tm__pk(r, nd))) nd++;
    if (nd > 9) {
        for (k = 0; k < nd; k++) tm__wordz(o, tm__ones[tm__adv(r) - '0']);
        if (money) tm__wordz(o, "DOLLARS");
        return;
    }
    for (k = 0; k < nd; k++) v = v * 10 + (unsigned long)(tm__adv(r) - '0');
    if (nd <= 3) {
        while (tm__pk(r, 0) == ',' && tm__isd(tm__pk(r, 1)) && tm__isd(tm__pk(r, 2)) && tm__isd(tm__pk(r, 3))
               && !tm__isd(tm__pk(r, 4)) && v <= 4294966UL) {
            tm__adv(r);
            for (k = 0; k < 3; k++) v = v * 10 + (unsigned long)(tm__adv(r) - '0');
        }
    }
    dec = tm__pk(r, 0) == '.' && tm__isd(tm__pk(r, 1));
    if (!dec && !money) {
        int a = tm__upper(tm__pk(r, 0)), b = tm__upper(tm__pk(r, 1));
        ord = ((a == 'S' && b == 'T') || (a == 'N' && b == 'D') || (a == 'R' && b == 'D') || (a == 'T' && b == 'H'))
              && !tm__islet(tm__pk(r, 2));
    }
    if (money && dec && tm__isd(tm__pk(r, 2)) && !tm__isd(tm__pk(r, 3))) {   /* "$3.50" */
        unsigned long cents;
        tm__number(o, v, 0);
        tm__wordz(o, v == 1 ? "DOLLAR" : "DOLLARS");
        tm__adv(r);
        cents = (unsigned long)(tm__adv(r) - '0') * 10;
        cents += (unsigned long)(tm__adv(r) - '0');
        if (cents) { tm__wordz(o, "AND"); tm__number(o, cents, 0); tm__wordz(o, cents == 1 ? "CENT" : "CENTS"); }
        return;
    }
    tm__number(o, v, ord);
    if (ord) { tm__adv(r); tm__adv(r); }
    if (dec) {
        tm__adv(r);
        tm__wordz(o, "POINT");
        while (tm__isd(tm__pk(r, 0))) tm__wordz(o, tm__ones[tm__adv(r) - '0']);
    }
    if (money) tm__wordz(o, v == 1 && !dec ? "DOLLAR" : "DOLLARS");
}

int tm_text_to_phonemes(const char *text, char *out, int cap)
{
    tm__out o;
    tm__rd r;
    if (cap <= 0) return -1;
    o.buf = out; o.cap = cap; o.len = 0; o.trunc = 0; out[0] = 0;
    r.p = (const unsigned char *)(text ? text : ""); r.q[0] = 0; r.qi = 0; r.prev = 0;
    while (!o.trunc) {
        int c = tm__pk(&r, 0), n1, n2;
        const char *sym;
        if (!c) break;
        n1 = tm__pk(&r, 1); n2 = tm__pk(&r, 2);
        if (tm__islet(c)) tm__read_word(&o, &r);
        else if (tm__isd(c)) tm__read_number(&o, &r, 0);
        else if (c == '$' && tm__isd(n1)) { tm__adv(&r); tm__read_number(&o, &r, 1); }
        else if (c == '-' && !tm__islet(r.prev) && !tm__isd(r.prev) && (tm__isd(n1) || (n1 == '.' && tm__isd(n2)))) {
            tm__wordz(&o, "MINUS"); tm__adv(&r);
        } else if (c == '.' && tm__isd(n1) && !tm__islet(r.prev)) {
            tm__wordz(&o, "POINT"); tm__adv(&r);
            while (tm__isd(tm__pk(&r, 0))) tm__wordz(&o, tm__ones[tm__adv(&r) - '0']);
        } else if ((sym = strchr(tm__symbols, c)) != 0) {
            tm__wordz(&o, tm__symbol_words[sym - tm__symbols]); tm__adv(&r);
        } else if (c == '{') {           /* {phonemes} are said as written */
            char t[64];
            int tl = 0;
            tm__adv(&r);
            while ((c = tm__adv(&r)) != 0 && c != '}') {
                int e = tm__upper(c);
                if (tm__isl(e) || tm__isd(e)) { if (tl < 63) t[tl++] = (char)e; }
                else {
                    if (tl) { tm__cat(&o, t, tl); tl = 0; }
                    if (tm__in(e, ".,?!;:_")) { char pc = (char)e; tm__cat(&o, &pc, 1); }
                }
            }
            if (tl) tm__cat(&o, t, tl);
        } else if (c == '[') {          /* [emotion] tags are never spoken */
            while ((c = tm__adv(&r)) != 0 && c != ']') {}
        } else {
            if (tm__in(c, ".,?!;:")) { char pc = (char)c; tm__cat(&o, &pc, 1); }
            tm__adv(&r);
        }
    }
    return o.trunc ? -1 : o.len;
}

/* ---- emotions -------------------------------------------------------------
   Each emotion changes the voice roughly the way acted emotional speech
   does (after Murray & Arnott 1993): pitch level and range, speaking rate,
   accent strength, how far statements fall, pause length, loudness,
   breathiness, vocal tension (a pressed, brighter voice), tremor,
   irregularity, articulation effort and whispering. */
static const char *const tm__emonames[TM_EMOTIONS] = {
 "neutral", "happy", "sad", "angry", "afraid", "surprised", "disgusted", "whisper", "calm" };
static const double tm__emotab[TM_EMOTIONS][13] = {
 /* pitch range speed accent fall pause volume breath tense tremor jitter artic whisper */
 { 1.00, 1.00, 1.00, 1.00, 1.00, 1.00, 1.00,  0.00,  0.00, 0.000, 1.0, 1.00, 0.0 }, /* neutral   */
 { 1.18, 1.45, 1.08, 1.20, 0.80, 0.85, 1.10,  0.05,  0.35, 0.000, 1.0, 1.05, 0.0 }, /* happy     */
 { 0.88, 0.45, 0.80, 0.60, 1.20, 1.50, 0.75,  0.30, -0.50, 0.000, 1.4, 0.80, 0.0 }, /* sad       */
 { 1.08, 1.35, 1.12, 1.50, 1.40, 0.70, 1.35, -0.20,  1.00, 0.000, 1.6, 1.30, 0.0 }, /* angry     */
 { 1.30, 1.25, 1.22, 1.00, 0.70, 0.80, 0.90,  0.25,  0.10, 0.035, 3.0, 1.00, 0.0 }, /* afraid    */
 { 1.22, 1.90, 0.95, 1.60, 0.60, 1.00, 1.15,  0.10,  0.30, 0.000, 1.0, 1.05, 0.0 }, /* surprised */
 { 0.86, 1.20, 0.80, 1.10, 1.50, 1.30, 0.95,  0.10, -0.20, 0.000, 1.6, 1.10, 0.0 }, /* disgusted */
 { 1.00, 0.60, 0.92, 0.80, 1.00, 1.15, 0.95,  0.00,  0.00, 0.000, 1.0, 0.90, 1.0 }, /* whisper   */
 { 0.95, 0.70, 0.88, 0.80, 0.90, 1.25, 0.85,  0.10, -0.25, 0.000, 0.8, 0.95, 0.0 }  /* calm      */
};

static double tm__lerp1(double a, double v, double lo) { double x = 1.0 + a * (v - 1.0); return x < lo ? lo : x; }

static void tm__setmood(tm_synth *s, int e, float amount)
{
    const double *t;
    double a = amount < 0.f ? 0.0 : amount > 2.f ? 2.0 : (double)amount;
    tm_mood *m = &s->mood;
    if (e < 0 || e >= TM_EMOTIONS) e = TM_NEUTRAL;
    t = tm__emotab[e];
    m->pitch = tm__lerp1(a, t[0], 0.2); m->range = tm__lerp1(a, t[1], 0.0);
    m->speed = tm__lerp1(a, t[2], 0.1); m->accent = tm__lerp1(a, t[3], 0.0);
    m->fall = tm__lerp1(a, t[4], -2.0); m->pause = tm__lerp1(a, t[5], 0.1);
    m->volume = tm__lerp1(a, t[6], 0.0);
    m->breath = a * t[7]; m->tense = a * t[8]; m->tremor = a * t[9];
    m->jitter = tm__lerp1(a, t[10], 0.0); m->artic = tm__lerp1(a, t[11], 0.0);
    m->whisper = a * t[12]; if (m->whisper > 1.0) m->whisper = 1.0;
}

int tm_emotion_from_name(const char *name)
{
    int i, k;
    if (!name) return -1;
    for (i = 0; i <= TM_EMOTIONS; i++) {
        const char *n = i < TM_EMOTIONS ? tm__emonames[i] : "scared";
        for (k = 0; n[k] && tm__upper((unsigned char)name[k]) == tm__upper((unsigned char)n[k]); k++) {}
        if (!n[k] && !name[k]) return i < TM_EMOTIONS ? i : TM_AFRAID;
    }
    return -1;
}

/* A leading "[angry]" or "[angry 0.5]" tag sets the emotion for this line.
   Returns the text after the tag. */
static const char *tm__tag(tm_synth *s, const char *t)
{
    const char *p = t;
    char nm[16];
    int nl = 0, e;
    double amt = 1.0;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '[') return t;
    p++;
    while (*p == ' ') p++;
    while (tm__isl(tm__upper((unsigned char)*p)) && nl < 15) nm[nl++] = *p++;
    nm[nl] = 0;
    while (*p == ' ') p++;
    if ((*p >= '0' && *p <= '9') || *p == '.') {
        double v = 0.0, f = 1.0;
        while (*p >= '0' && *p <= '9') v = v * 10.0 + (*p++ - '0');
        if (*p == '.') { p++; while (*p >= '0' && *p <= '9') { f /= 10.0; v += (*p++ - '0') * f; } }
        amt = v;
    }
    while (*p == ' ') p++;
    if (*p != ']') return t;
    e = tm_emotion_from_name(nm);
    if (e >= 0) tm__setmood(s, e, (float)amt);
    return p + 1;
}

/* ---- segment building --------------------------------------------------- */
static int tm__find_ph(const char *s, int n)
{
    int i;
    for (i = 0; tm__phon[i].name[0]; i++) {
        const char *nm = tm__phon[i].name;
        if ((int)strlen(nm) == n && strncmp(nm, s, n) == 0) return i;
    }
    return -1;
}

static int tm__obstruent(const tm__ph *ph)
{
    return ph->type == TM_FRI || ph->type == TM_STP || ph->type == TM_AFF || ph->type == TM_ASP;
}

static void tm__ph_params(float *p, const tm__ph *ph, int end)
{
    int k;
    for (k = 0; k < 3; k++) {
        p[TM_F1 + k] = (float)((end && ph->e[0]) ? ph->e[k] : ph->f[k]);
        p[TM_B1 + k] = (float)ph->bw[k];
    }
    p[TM_NZ] = ph->type == TM_NAS ? 450.f : 270.f;   /* 270 = cancels the nasal pole */
    p[TM_AV] = ph->av; p[TM_AF] = ph->af;
    p[TM_FF] = (float)ph->ff; p[TM_BF] = (float)ph->bf; p[TM_AH] = ph->ah;
    /* voiced obstruents pull the pitch down a little */
    p[TM_PO] = ((ph->flags & TM_VOICED) && tm__obstruent(ph)) ? -0.06f : 0.f;
}

/* How strongly a consonant's F2 follows the neighbouring vowel. */
static float tm__coart(const char *nm)
{
    if (!nm[1] && strchr("PBMFVW", nm[0])) return 0.6f;
    if (!nm[1] && strchr("RLY", nm[0])) return 0.15f;
    return 0.35f;
}

/* Durations are worked out in double precision so the C and JS versions
   round them to exactly the same number of samples. */
static tm_segment *tm__push(tm_synth *s, int ph, double ms, double ftr, double atr, int flags)
{
    tm_segment *g;
    double sp = (double)s->voice.speed * s->mood.speed;
    double k = (double)s->sample_rate / (1000.0 * (sp > 0.05 ? sp : 0.05));
    if (s->nseg >= TM_MAX_SEGMENTS) return 0;
    g = &s->seg[s->nseg++];
    memset(g, 0, sizeof *g);
    g->ph = (unsigned char)(ph < 0 ? 255 : ph);
    g->flags = (unsigned char)flags;
    g->dur = (int)(ms * s->xr * k); if (g->dur < 1) g->dur = 1;
    g->ftr = (int)(ftr * s->xr * k); g->atr = (int)(atr * s->xr * k);
    if (ph >= 0) { tm__ph_params(g->a, &tm__phon[ph], 0); tm__ph_params(g->b, &tm__phon[ph], 1); }
    return g;
}

static int tm__is_pause_ch(int c) { return tm__in(c, ".,?!;:_"); }

static void tm__key(tm_synth *s, int t, float f)
{
    if (s->nkey >= 3 * TM_MAX_SEGMENTS + 2) return;
    if (s->nkey > 0 && t < s->keyt[s->nkey - 1]) t = s->keyt[s->nkey - 1];
    s->keyt[s->nkey] = t; s->keyf[s->nkey++] = f;
}

/* Sentence melody: a gently falling baseline, pitch peaks on accented
   syllables (strongest on the last one), then a fall for statements, a rise
   for questions and a small rise before commas. */
static void tm__pitch(tm_synth *s)
{
    float base = (float)(s->voice.pitch * s->mood.pitch), into = (float)(s->voice.intonation * s->mood.range);
    float accent = (float)s->mood.accent, fall = (float)s->mood.fall;
    int i = 0, j, n = s->nseg;
    s->nkey = 0;
    while (i < n) {
        int first = i, last, lastv = -1, nuc = -1, acc = 0, punct = '.';
        float T0, T1, pb, pi, nb;
        while (i < n && !((s->seg[i].flags & TM_SPAUSE) && s->seg[i].punct != '_')) i++;
        last = i - 1;
        if (i < n) punct = s->seg[i].punct;
        i++;
        if (last < first) continue;
        if (punct == '!') { pb = base * 1.06f; pi = into * 1.3f; nb = 0.26f; }   /* exclaimed: higher, livelier */
        else { pb = base; pi = into; nb = 0.2f; }
        T0 = (float)s->seg[first].start;
        T1 = (float)(s->seg[last].start + s->seg[last].dur);
        for (j = first; j <= last; j++) {
            if (!(s->seg[j].flags & TM_SVOWEL)) continue;
            lastv = j;
            if (s->seg[j].stress == 1) nuc = j;
        }
        for (j = first; j <= last; j++) {
            tm_segment *g = &s->seg[j];
            float frac, line, bump = 0.f;
            if (!(g->flags & TM_SVOWEL)) continue;
            frac = T1 > T0 ? ((float)g->start + g->dur * 0.5f - T0) / (T1 - T0) : 0.5f;
            line = 1.0f + pi * 0.07f * (1.0f - 2.0f * frac);
            if (nuc >= 0 && j > nuc) line -= pi * 0.05f;
            if (g->stress == 1) {
                if (j == nuc) bump = punct == '?' ? -0.04f : nb;
                else bump = acc == 0 ? 0.16f : 0.08f;
                acc++;
            } else if (g->stress == 2) bump = 0.04f;
            if (bump > 0.05f) tm__key(s, g->start, pb * line);
            tm__key(s, g->start + (int)(g->dur * 0.4), pb * (line + pi * bump * accent));
            if (j == lastv) {
                float e = punct == '?' ? 1.0f + 0.4f * pi
                        : (punct == ',' || punct == ';' || punct == ':') ? 1.0f + 0.06f * pi
                        : 1.0f - 0.22f * pi * fall;
                tm__key(s, g->start + g->dur, pb * e);
            }
        }
    }
}

static int tm__consonant_tok(const unsigned char *tp, int nt, int i)
{
    return i >= 0 && i < nt && tp[i] != 254 && tm__phon[tp[i]].type >= TM_APX;
}

/* Builds the segments for ph[0..len). endc: the pause added at the end if
   the part does not end with one (0 = a short full stop). */
static void tm__build(tm_synth *s, const char *ph, int len, int endc)
{
    unsigned char tp[TM_MAX_SEGMENTS], ts[TM_MAX_SEGMENTS], pp[TM_MAX_SEGMENTS];
    int nt = 0, i, j, k, t;
    float breath = tm__clamp(s->voice.breath + (float)s->mood.breath, 0.f, 1.f);
    const char *c = ph, *stop = ph + len;
    s->xr = 1.0;
    while (c < stop) {
        if (tm__is_pause_ch(*c)) {
            if (nt < TM_MAX_SEGMENTS) { tp[nt] = 254; ts[nt++] = (unsigned char)*c; }
            c++;
        } else if (tm__isl(tm__upper(*c))) {
            char nm[3]; int nl = 0, id, st = 1;
            while (c < stop && tm__isl(tm__upper(*c))) { if (nl < 2) nm[nl] = (char)tm__upper(*c); nl++; c++; }
            if (c < stop && *c >= '0' && *c <= '9') { st = *c - '0'; c++; }
            id = nl <= 2 ? tm__find_ph(nm, nl) : -1;
            if (id >= 0 && nt < TM_MAX_SEGMENTS) { tp[nt] = (unsigned char)id; ts[nt++] = (unsigned char)st; }
        } else c++;
    }
    if (nt == 0 || tp[nt - 1] != 254) {
        if (nt < TM_MAX_SEGMENTS) { tp[nt] = 254; ts[nt++] = (unsigned char)endc; } /* implicit end */
    }
    /* a phrase made only of small words ("We did it!") still gets one
       accent, on its last full vowel */
    for (i = 0; i < nt;) {
        int best = -1, has = 0;
        for (j = i; j < nt && !(tp[j] == 254 && ts[j] != '_'); j++) {
            if (tp[j] == 254 || tm__phon[tp[j]].type > TM_DIP) continue;
            if (ts[j] == 1) has = 1;
            if (tm__phon[tp[j]].name[1] != 'X') best = j;
        }
        if (!has && best >= 0) ts[best] = 1;
        i = j + 1;
    }
    /* each token's phrase-final punctuation: exclaimed phrases go faster */
    for (j = '.', i = nt - 1; i >= 0; i--) {
        if (tp[i] == 254 && ts[i] != '_') j = ts[i] ? ts[i] : '.';
        pp[i] = (unsigned char)j;
    }
    s->nseg = 0;
    tm__push(s, -1, 15, 30, 25, TM_SPAUSE)->punct = '_';
    for (i = 0; i < nt; i++) {
        const tm__ph *P;
        tm_segment *g;
        int nextv;
        double cl;
        s->xr = (tp[i] != 254 && pp[i] == '!') ? 0.87 : 1.0;
        if (tp[i] == 254) {
            int pc = ts[i];
            double ms = pc == ',' ? 170. : (pc == ';' || pc == ':') ? 220. : pc == '_' ? 90. : pc == 0 ? 60. : 330.;
            ms *= s->mood.pause;
            g = tm__push(s, -1, ms, 30, 25, TM_SPAUSE);
            if (g) g->punct = (unsigned char)(pc ? pc : '.');
            continue;
        }
        P = &tm__phon[tp[i]];
        nextv = (i + 1 < nt && tp[i + 1] != 254 && tm__phon[tp[i + 1]].type <= TM_APX);
        /* consonants in clusters are shorter */
        cl = (tm__consonant_tok(tp, nt, i - 1) || tm__consonant_tok(tp, nt, i + 1)) ? 0.8 : 1.0;
        switch (P->type) {
        case TM_VOW: case TM_DIP: {
            double f = 1.0;
            int reduced = (P->name[0] == 'A' || P->name[0] == 'I') && P->name[1] == 'X';
            if (!reduced) f = ts[i] == 0 ? 0.6 : ts[i] == 2 ? 0.85 : 1.0;
            if (tm__consonant_tok(tp, nt, i + 1)) {
                const tm__ph *Q = &tm__phon[tp[i + 1]];
                if (tm__obstruent(Q) && (Q->flags & TM_VOICED)) f *= 1.2;        /* "bead" */
                else if ((Q->type == TM_STP || Q->type == TM_AFF) && !(Q->flags & TM_VOICED)) f *= 0.85; /* "beat" */
            }
            g = tm__push(s, tp[i], P->dur * f, 50, 25, TM_SVOWEL);
            if (g) g->stress = ts[i];
            break; }
        case TM_APX: tm__push(s, tp[i], P->dur * cl, 40, 20, 0); break;
        case TM_NAS: tm__push(s, tp[i], P->dur * cl, 30, 10, (P->flags & TM_VELAR) ? TM_SVELAR : 0); break;
        case TM_FRI: tm__push(s, tp[i], P->dur * cl, 30, 10, 0); break;
        case TM_ASP: tm__push(s, tp[i], P->dur, 30, 10, TM_SINHERIT); break;
        case TM_STP: case TM_AFF: {
            int voiced = P->flags & TM_VOICED, vel = (P->flags & TM_VELAR) ? TM_SVELAR : 0;
            g = tm__push(s, tp[i], P->dur * cl, 40, 6, vel);
            if (g) { g->a[TM_AV] = g->b[TM_AV] = voiced ? 0.25f : 0.f; g->a[TM_AF] = g->b[TM_AF] = 0; }
            g = tm__push(s, tp[i], P->type == TM_AFF ? 8.f : 10.f, 5, 2, vel);
            if (g) {
                g->a[TM_AV] = g->b[TM_AV] = voiced ? 0.3f : 0.f;
                if (P->type == TM_AFF) { g->a[TM_AF] = g->b[TM_AF] = P->af * 0.5f; g->a[TM_FF] = g->b[TM_FF] = 4500; g->a[TM_BF] = g->b[TM_BF] = 2500; }
            }
            if (P->type == TM_AFF) {
                g = tm__push(s, tp[i], (voiced ? 55. : 80.) * cl, 30, 8, 0);
                if (g) g->a[TM_AV] = g->b[TM_AV] = voiced ? 0.4f : 0.f;
            } else if (P->flags & TM_ASPIR) {
                int afters = i > 0 && tp[i - 1] != 254 && tm__phon[tp[i - 1]].name[0] == 'S' && !tm__phon[tp[i - 1]].name[1];
                double ms = afters ? 8. : nextv ? 45. : 18.;
                g = tm__push(s, tp[i], ms, 30, 6, TM_SINHERIT);
                if (g) { g->a[TM_AF] = g->b[TM_AF] = 0; g->a[TM_AH] = g->b[TM_AH] = 0.45f; }
            }
            break; }
        }
    }
    s->xr = 1.0;
    /* phrase-final lengthening of the last syllable */
    for (i = 1; i < s->nseg; i++) {
        if ((s->seg[i].flags & TM_SPAUSE) && s->seg[i].punct != '_') {
            for (j = i - 1; j >= 0 && !(s->seg[j].flags & TM_SPAUSE); j--) {
                if (s->seg[j].flags & TM_SVOWEL) { s->seg[j].dur = (int)(s->seg[j].dur * 1.3); break; }
                s->seg[j].dur = (int)(s->seg[j].dur * 1.2);
            }
        }
    }
    /* velar loci follow the neighbouring vowel */
    for (i = 0; i < s->nseg; i++) {
        tm_segment *g = &s->seg[i], *v = 0;
        float f2;
        if (!(g->flags & TM_SVELAR)) continue;
        for (j = i + 1; j < s->nseg && j <= i + 4 && !(s->seg[j].flags & TM_SPAUSE); j++)
            if (s->seg[j].flags & TM_SVOWEL) { v = &s->seg[j]; break; }
        if (!v) for (j = i - 1; j >= 0 && !(s->seg[j].flags & TM_SPAUSE); j--)
            if (s->seg[j].flags & TM_SVOWEL) { v = &s->seg[j]; break; }
        f2 = v ? tm__clamp((v > g ? v->a[TM_F2] : v->b[TM_F2]) * 1.1f, 1300.f, 2300.f) : 1800.f;
        g->a[TM_F2] = g->b[TM_F2] = f2;
        g->a[TM_F3] = g->b[TM_F3] = tm__clamp(f2 + 400.f, 2400.f, 3000.f);
        if (g->a[TM_AF] > 0 && g->a[TM_FF] == 0) { g->a[TM_FF] = g->b[TM_FF] = f2; }
    }
    /* other consonants lean toward the vowel they belong to */
    for (i = 0; i < s->nseg; i++) {
        tm_segment *g = &s->seg[i], *v = 0;
        const tm__ph *P;
        float kc, vf2, vf3;
        if (g->ph == 255 || (g->flags & (TM_SVELAR | TM_SINHERIT | TM_SPAUSE))) continue;
        P = &tm__phon[g->ph];
        if (P->type <= TM_DIP || P->type == TM_ASP) continue;
        for (j = i + 1; j < s->nseg && j <= i + 4 && !(s->seg[j].flags & TM_SPAUSE); j++)
            if (s->seg[j].flags & TM_SVOWEL) { v = &s->seg[j]; break; }
        if (!v) for (j = i - 1; j >= 0 && j >= i - 4 && !(s->seg[j].flags & TM_SPAUSE); j--)
            if (s->seg[j].flags & TM_SVOWEL) { v = &s->seg[j]; break; }
        if (!v) continue;
        kc = tm__coart(P->name);
        vf2 = v > g ? v->a[TM_F2] : v->b[TM_F2];
        vf3 = v > g ? v->a[TM_F3] : v->b[TM_F3];
        g->a[TM_F2] = g->b[TM_F2] = P->f[1] + kc * (vf2 - P->f[1]);
        g->a[TM_F3] = g->b[TM_F3] = P->f[2] + 0.5f * kc * (vf3 - P->f[2]);
    }
    /* vowels next to nasals get nasalised; voiceless consonants raise the
       pitch of the next vowel's start; phrase edges get a breathy touch */
    for (i = 0; i < s->nseg; i++) {
        tm_segment *g = &s->seg[i], *pv = i > 0 ? &s->seg[i - 1] : 0, *nx = i + 1 < s->nseg ? &s->seg[i + 1] : 0;
        if (!(g->flags & TM_SVOWEL)) continue;
        if (nx && nx->ph != 255 && tm__phon[nx->ph].type == TM_NAS) g->b[TM_NZ] = 360.f;
        if (pv && pv->ph != 255 && tm__phon[pv->ph].type == TM_NAS) g->a[TM_NZ] = 360.f;
        if (pv && pv->ph != 255 && tm__obstruent(&tm__phon[pv->ph]) && !(tm__phon[pv->ph].flags & TM_VOICED)) g->a[TM_PO] = 0.07f;
        if (pv && (pv->flags & TM_SPAUSE)) g->a[TM_AH] = 0.35f * breath;
        if (nx && (nx->flags & TM_SPAUSE)) g->b[TM_AH] = 0.35f * breath;
    }
    /* aspiration takes the formants of what follows */
    for (i = s->nseg - 1; i >= 0; i--) {
        tm_segment *g = &s->seg[i];
        if (!(g->flags & TM_SINHERIT)) continue;
        for (k = 0; k < TM_AV; k++) {
            if (i + 1 < s->nseg && !(s->seg[i + 1].flags & TM_SPAUSE)) g->a[k] = g->b[k] = s->seg[i + 1].a[k];
            else if (i > 0) g->a[k] = g->b[k] = s->seg[i - 1].b[k];
        }
    }
    /* pauses keep neighbouring formants so fades stay clean */
    for (i = 0; i < s->nseg; i++) {
        tm_segment *g = &s->seg[i];
        if (!(g->flags & TM_SPAUSE)) continue;
        for (k = 0; k < TM_AV; k++) {
            float pv = i > 0 ? s->seg[i - 1].b[k] : (i + 1 < s->nseg ? s->seg[i + 1].a[k] : 500.f + 1000.f * k);
            float nv = i + 1 < s->nseg ? s->seg[i + 1].a[k] : pv;
            if (k >= TM_B1 && k <= TM_B3) { pv = (float)(k == TM_B1 ? 60 : k == TM_B2 ? 90 : 150); nv = pv; }
            g->a[k] = pv; g->b[k] = nv;
        }
    }
    /* noise filter settings for segments without frication */
    for (i = 0; i < s->nseg; i++) {
        tm_segment *g = &s->seg[i];
        if (g->a[TM_AF] > 0 || g->b[TM_AF] > 0) continue;
        g->a[TM_FF] = g->b[TM_FF] = i > 0 ? s->seg[i - 1].b[TM_FF] : 3000.f;
        g->a[TM_BF] = g->b[TM_BF] = i > 0 ? s->seg[i - 1].b[TM_BF] : 2000.f;
    }
    for (i = s->nseg - 2; i >= 0; i--) {
        tm_segment *g = &s->seg[i], *nx = &s->seg[i + 1];
        if (g->a[TM_AF] > 0 || g->b[TM_AF] > 0) continue;
        if (nx->a[TM_AF] > 0) {
            g->a[TM_FF] = g->b[TM_FF] = nx->a[TM_FF];
            g->a[TM_BF] = g->b[TM_BF] = nx->a[TM_BF];
        }
    }
    /* start times */
    for (t = 0, i = 0; i < s->nseg; i++) { s->seg[i].start = t; t += s->seg[i].dur; }
    s->total = t;
    tm__pitch(s);
    s->t = 0; s->cur = 0; s->curkey = 0;
}

/* segments one phoneme makes (stops: closure, burst and maybe aspiration) */
static int tm__nsegs(int id)
{
    const tm__ph *P = &tm__phon[id];
    return P->type == TM_AFF ? 3 : P->type == TM_STP ? ((P->flags & TM_ASPIR) ? 3 : 2) : 1;
}

/* Where the part of t[] starting at `from` ends: all of it if it fits in
   TM_MAX_SEGMENTS, else after the last whole phrase that fits, else (one
   very long phrase) at a syllable edge, with *cut set. */
static int tm__chunk_end(const char *t, int from, int len, int *cut)
{
    int pass, i, n = 1, last, edge, pv, endp = 1;
    *cut = 0;
    for (pass = 0; pass < 2; pass++) {
        n = 1; last = -1; edge = -1; pv = 0; endp = 1;       /* 1: the opening pause */
        for (i = from; i < len;) {
            int j = i, add = 0, id = -1, c = t[i];
            if (tm__is_pause_ch(c)) { j = i + 1; add = 1; }
            else if (tm__isl(tm__upper(c))) {
                char nm[3]; int nl = 0;
                while (j < len && tm__isl(tm__upper(t[j]))) { if (nl < 2) nm[nl] = (char)tm__upper(t[j]); nl++; j++; }
                if (j < len && t[j] >= '0' && t[j] <= '9') j++;
                id = nl <= 2 ? tm__find_ph(nm, nl) : -1;
                if (id >= 0) add = tm__nsegs(id);
            } else { i++; continue; }
            if (pass == 1 && n + add + 1 > TM_MAX_SEGMENTS) {   /* +1: a closing pause */
                if (last > from) return last;
                *cut = 1;
                return edge > from ? edge : i;
            }
            n += add;
            if (id < 0 && add) {                     /* a pause */
                if (c != '_') last = j; else edge = j;
                pv = 0; endp = 1;
            } else if (id >= 0) {
                int vow = tm__phon[id].type <= TM_DIP;
                if (!vow && pv) edge = i;            /* a consonant after a vowel */
                pv = vow; endp = 0;
            }
            i = j;
        }
        if (pass == 0 && n + (endp ? 0 : 1) <= TM_MAX_SEGMENTS) return len;
    }
    return len;
}

static void tm__part(tm_synth *s, int from)    /* build the part at from */
{
    int cut, end = tm__chunk_end(s->text, from, s->tlen, &cut);
    tm__build(s, s->text + from, end - from, cut ? ',' : 0);
    s->tpos = end;
}

/* Builds the first part of text[]; a long line is built a few phrases at a
   time as it plays, so every part is built once here to add up its length. */
static void tm__start(tm_synth *s)
{
    s->tlen = (int)strlen(s->text);
    s->base = 0;
    tm__part(s, 0);
    s->all = s->total;
    if (s->tpos < s->tlen) {
        while (s->tpos < s->tlen) { tm__part(s, s->tpos); s->all += s->total; }
        tm__part(s, 0);
    }
}

/* ---- synthesis ---------------------------------------------------------- */
/* transition width at one edge of segment i (side 0 = start, 1 = end) */
static int tm__wid(const tm_synth *s, int i, int side, int fast)
{
    const tm_segment *g = &s->seg[i];
    int j = side ? i + 1 : i - 1, w;
    if (j < 0 || j >= s->nseg) return 0;
    w = fast ? (g->atr < s->seg[j].atr ? g->atr : s->seg[j].atr) : g->ftr;
    if (w > g->dur / 2) w = g->dur / 2;
    return w;
}

static float tm__steady(const tm_segment *g, int k, int u)
{
    return g->a[k] + (g->b[k] - g->a[k]) * (float)u / (float)g->dur;
}

/* Parameters at sample u of segment i. Each boundary is crossed with one
   S-shaped curve from the steady value of one segment to the next. */
static void tm__eval(const tm_synth *s, int i, int u, float *out)
{
    const tm_segment *g = &s->seg[i];
    int k, f, d = g->dur, wl[2], wr[2], pw[2], nw[2];
    for (f = 0; f < 2; f++) {
        wl[f] = tm__wid(s, i, 0, f);
        wr[f] = tm__wid(s, i, 1, f);
        pw[f] = i > 0 ? tm__wid(s, i - 1, 1, f) : 0;
        nw[f] = i + 1 < s->nseg ? tm__wid(s, i + 1, 0, f) : 0;
    }
    for (k = 0; k < TM_NP; k++) {
        float A, B, x;
        f = k >= TM_AV;
        if (wl[f] > 0 && u < wl[f]) {
            const tm_segment *pv = &s->seg[i - 1];
            A = tm__steady(pv, k, pv->dur - pw[f]);
            B = tm__steady(g, k, wl[f]);
            x = (float)(pw[f] + u) / (float)(pw[f] + wl[f]);
        } else if (wr[f] > 0 && u > d - wr[f]) {
            const tm_segment *nx = &s->seg[i + 1];
            A = tm__steady(g, k, d - wr[f]);
            B = tm__steady(nx, k, nw[f]);
            x = (float)(u - (d - wr[f])) / (float)(wr[f] + nw[f]);
        } else { out[k] = tm__steady(g, k, u); continue; }
        out[k] = A + (B - A) * x * x * (3.0f - 2.0f * x);
    }
}

static void tm__reso(float f, float bw, float sr, float *a, float *b, float *c)
{
    float r;
    if (f >= sr * 0.45f) { *a = 1; *b = 0; *c = 0; return; }
    r = (float)exp(-3.14159265f * bw / sr);
    *c = -r * r;
    *b = 2.0f * r * (float)cos(6.28318531f * f / sr);
    *a = 1.0f - *b - *c;
}

static float tm__rand(unsigned *r)
{
    *r ^= *r << 13; *r &= 0xFFFFFFFFu; *r ^= *r >> 17; *r ^= *r << 5; *r &= 0xFFFFFFFFu;
    return (float)(*r >> 8) * (1.0f / 8388608.0f) - 1.0f;
}

static void tm__update(tm_synth *s)
{
    float sr = (float)s->sample_rate, *p = s->p, f[4], bw[4], w0, alpha, cw, a0, q, ff, T, wob, a, b, c, into;
    int k;
    while (s->cur < s->nseg - 1 && s->t >= s->seg[s->cur].start + s->seg[s->cur].dur) s->cur++;
    tm__eval(s, s->cur, s->t - s->seg[s->cur].start, p);
    /* source amplitudes ramp sample by sample to the new values */
    if (s->fresh) { s->av = p[TM_AV]; s->af = p[TM_AF]; s->ah = p[TM_AH]; s->fresh = 0; }
    s->dav = (p[TM_AV] - s->av) / TM_BLOCK;
    s->daf = (p[TM_AF] - s->af) / TM_BLOCK;
    s->dah = (p[TM_AH] - s->ah) / TM_BLOCK;
    /* pitch: melody keys, then slow drift + vibrato, then micro-prosody */
    while (s->curkey < s->nkey - 1 && s->t >= s->keyt[s->curkey + 1]) s->curkey++;
    if (s->nkey == 0) s->f0 = s->voice.pitch;
    else if (s->t <= s->keyt[0]) s->f0 = s->keyf[0];
    else if (s->curkey >= s->nkey - 1) s->f0 = s->keyf[s->nkey - 1];
    else {
        int t0 = s->keyt[s->curkey], t1 = s->keyt[s->curkey + 1];
        float x = t1 > t0 ? (float)(s->t - t0) / (float)(t1 - t0) : 0.f;
        s->f0 = s->keyf[s->curkey] + (s->keyf[s->curkey + 1] - s->keyf[s->curkey]) * x;
    }
    T = (float)(s->base + s->t) / sr;
    wob = s->voice.wobble;
    s->f0 *= 1.0f + wob * (0.004f * (float)sin(32.0442f * T) + 0.008f * (float)sin(4.2097f * T)
                         + 0.006f * (float)sin(8.2310f * T + 1.0f));
    if (s->mood.tremor > 0.0)     /* a shaky, frightened voice */
        s->f0 *= 1.0f + (float)s->mood.tremor * (0.7f * (float)sin(45.867f * T) + 0.3f * (float)sin(69.743f * T + 2.0f));
    into = s->voice.intonation < 1.f ? s->voice.intonation : 1.f;
    s->f0 *= 1.0f + p[TM_PO] * into;
    if (s->f0 < 20.f) s->f0 = 20.f;
    /* keep loudness roughly even across voice pitches */
    s->pgain = tm__clamp(110.0f / s->f0, 0.35f, 2.5f);
    /* vocal tract */
    f[0] = tm__clamp(p[TM_F1] * s->voice.mouth, 150.f, 1400.f);
    f[1] = tm__clamp(p[TM_F2] * s->voice.throat, f[0] + 150.f, 3200.f);
    f[2] = p[TM_F3] > f[1] + 200.f ? p[TM_F3] : f[1] + 200.f;
    f[3] = 3500.f;
    bw[0] = p[TM_B1]; bw[1] = p[TM_B2]; bw[2] = p[TM_B3]; bw[3] = 250.f;
    for (k = 0; k < 4; k++) tm__reso(f[k], bw[k], sr, &s->ra[k], &s->rb[k], &s->rc[k]);
    tm__reso(270.f, 100.f, sr, &s->ra[4], &s->rb[4], &s->rc[4]);         /* nasal pole */
    tm__reso(tm__clamp(p[TM_NZ], 150.f, 3000.f), 100.f, sr, &a, &b, &c); /* nasal zero */
    if (a == 1.f && b == 0.f) { s->za = 1; s->zb = 0; s->zc = 0; }
    else { s->za = 1.0f / a; s->zb = -b / a; s->zc = -c / a; }
    /* spectral tilt: breathier voices are softer in the highs */
    {   /* tense voices are brighter */
        float br = tm__clamp(s->voice.breath + (float)s->mood.breath, 0.f, 1.f);
        float fc = tm__clamp(4500.f - 2500.f * br + 2500.f * (float)s->mood.tense, 700.f, sr * 0.45f);
        s->tilt = 1.0f - (float)exp(-6.28318531f * fc / sr);
    }
    /* frication bandpass (constant 0 dB peak) */
    ff = tm__clamp(p[TM_FF], 300.f, sr * 0.45f);
    q = ff / (p[TM_BF] > 50.f ? p[TM_BF] : 50.f);
    w0 = 6.28318531f * ff / sr;
    cw = (float)cos(w0);
    alpha = (float)sin(w0) / (2.0f * q);
    a0 = 1.0f + alpha;
    s->fb0 = alpha / a0; s->fb2 = -alpha / a0;
    s->fa1 = -2.0f * cw / a0; s->fa2 = (1.0f - alpha) / a0;
    /* lip sync */
    {
        float av = tm__clamp(p[TM_AV], 0.f, 1.f), act = av > p[TM_AF] * 2.f ? av : p[TM_AF] * 2.f;
        s->open = tm__clamp((p[TM_F1] - 250.f) / 500.f, 0.f, 1.f) * av;
        s->round = tm__clamp((1400.f - p[TM_F2]) / 700.f, 0.f, 1.f) * (act > 1.f ? 1.f : act);
    }
}

int tm_generate(tm_synth *s, float *out, int n)
{
    float sr = (float)s->sample_rate, inv = 1.0f / sr, vol = s->voice.volume * (float)s->mood.volume;
    float breath = tm__clamp(s->voice.breath + (float)s->mood.breath, 0.f, 1.f);
    float jm = s->voice.wobble * (float)s->mood.jitter, artic = (float)s->mood.artic;
    float whisper = (float)s->mood.whisper;
    float hs = tm__clamp(s->voice.hiss, -1.f, 2.f), hg = (float)((1.0 + hs) * pow(2.0, hs));
    /* brightness: a shelf that lifts or cuts everything above about 1.5 kHz */
    float bri = tm__clamp(s->voice.brightness, -2.f, 2.f), bk = (float)pow(2.0, 1.5 * bri);
    float bc = 1.0f - (float)exp(-6.28318531 * 1500.0 / sr);
    float oq = tm__clamp(0.55f + 0.2f * breath - 0.12f * (float)s->mood.tense, 0.35f, 0.8f);
    int i, k, crush = s->voice.crush < 0 ? 0 : (s->voice.crush > 10 ? 10 : s->voice.crush);
    float levels = 0.f, hstep = 1.f;
    if (crush > 0) {   /* fewer bits and a lower sample rate as crush rises */
        levels = (float)pow(2.0, 9.0 - 0.6 * crush);
        hstep = (float)(16000.0 * pow(0.83, crush - 1)) / sr;
        if (hstep > 1.f) hstep = 1.f;
    }
    for (i = 0; i < n; i++) {
        float u = 0, noise, x, y, rad, fr, o, gate = 0.4f;
        if (s->t >= s->total) {
            if (s->tpos >= s->tlen) break;
            s->base += s->total;           /* a long line: build its next part */
            tm__part(s, s->tpos);
        }
        if ((s->t % TM_BLOCK) == 0) tm__update(s);
        s->av += s->dav; s->af += s->daf; s->ah += s->dah;
        /* glottal flow pulse (rises smoothly, closes sharply) */
        s->phase += s->f0 * s->jit * inv;
        if (s->phase >= 1.0f) {
            s->phase -= (float)floor(s->phase);
            s->jit = 1.0f + jm * 0.01f * tm__rand(&s->jrng);
            s->shim = 1.0f + jm * 0.05f * tm__rand(&s->jrng);
        }
        if (s->phase < oq) {
            float yy = s->phase / oq;
            u = 6.75f * yy * yy * (1.0f - yy);
            gate = 1.0f;
        }
        s->ty += s->tilt * (u * s->av * s->shim - s->ty);
        noise = tm__rand(&s->rng);
        x = s->ty * TM_KG * s->pgain * (1.0f - whisper)
          + noise * sr * (s->ah * TM_KA * artic * hg + breath * TM_KB * s->av * gate + whisper * TM_KW * s->av);
        /* nasal pole/zero pair, then the formant cascade */
        y = s->ra[4] * x + s->rb[4] * s->ry1[4] + s->rc[4] * s->ry2[4];
        s->ry2[4] = s->ry1[4]; s->ry1[4] = y;
        x = s->za * y + s->zb * s->zx1 + s->zc * s->zx2;
        s->zx2 = s->zx1; s->zx1 = y;
        for (k = 0; k < 4; k++) {
            y = s->ra[k] * x + s->rb[k] * s->ry1[k] + s->rc[k] * s->ry2[k];
            s->ry2[k] = s->ry1[k]; s->ry1[k] = y; x = y;
        }
        rad = (x - s->vprev) * sr * TM_KV;
        s->vprev = x;
        x = noise * s->af * TM_KF * artic * hg;
        fr = s->fb0 * x + s->fb2 * s->fx2 - s->fa1 * s->fy1 - s->fa2 * s->fy2;
        s->fx2 = s->fx1; s->fx1 = x; s->fy2 = s->fy1; s->fy1 = fr;
        x = rad + fr;
        if (bri != 0.f) { s->blp += bc * (x - s->blp); x = s->blp + (x - s->blp) * bk; }
        o = (float)tanh(x * vol);
        if (crush > 0) {
            s->hacc += hstep;
            if (s->hacc >= 1.f) {
                /* mid-rise quantizer scaled to the voice's real range, so quiet
                   sounds turn gritty instead of rounding away to silence */
                float q = tm__clamp(o / 0.6f, -1.f, 0.99999f);
                q = ((float)floor(q * levels) + 0.5f) / levels;
                s->hold = (o > 1e-4f || o < -1e-4f) ? q * 0.6f : 0.f;
                s->hacc -= (float)floor(s->hacc);
            }
            o = s->hold;
        }
        out[i] = o;
        s->t++;
    }
    if (s->t >= s->total && s->tpos >= s->tlen) { s->open = 0; s->round = 0; }
    return i;
}

/* ---- public API --------------------------------------------------------- */
void tm_voice_default(tm_voice *v)
{
    v->pitch = 110.f; v->speed = 1.f; v->mouth = 1.f; v->throat = 1.f;
    v->intonation = 1.f; v->volume = 1.f; v->crush = 0;
    v->breath = 0.3f; v->wobble = 1.f;
    v->emotion = TM_NEUTRAL; v->emotion_amount = 1.f;
    v->brightness = 0.f; v->hiss = 0.f;
}

void tm_set_voice(tm_synth *s, const tm_voice *v)
{
    if (v) s->voice = *v; else tm_voice_default(&s->voice);
}

static void tm__reset_dsp(tm_synth *s)
{
    int k;
    for (k = 0; k < 6; k++) s->ry1[k] = s->ry2[k] = 0;
    s->zx1 = s->zx2 = s->ty = s->vprev = s->hold = s->blp = 0;
    s->hacc = 1.f;
    s->fx1 = s->fx2 = s->fy1 = s->fy2 = 0;
    s->av = s->af = s->ah = s->dav = s->daf = s->dah = 0;
    s->phase = 0.99f; s->jit = 1.f; s->shim = 1.f; s->fresh = 1;
    s->open = s->round = 0;
}

void tm_init(tm_synth *s, int sample_rate, const tm_voice *v)
{
    memset(s, 0, sizeof *s);
    s->sample_rate = sample_rate > 4000 ? sample_rate : 22050;
    tm_set_voice(s, v);
    tm__setmood(s, s->voice.emotion, s->voice.emotion_amount);
    s->rng = 0x2545F491u;
    s->jrng = 0x9E3779B9u;
    tm__reset_dsp(s);
}

int tm_say_phonemes(tm_synth *s, const char *phonemes)
{
    const char *p;
    int n, r = 0;
    tm__setmood(s, s->voice.emotion, s->voice.emotion_amount);
    p = tm__tag(s, phonemes ? phonemes : "");
    n = (int)strlen(p);
    if (n >= TM_MAX_TEXT) { n = TM_MAX_TEXT - 1; r = -1; }
    memmove(s->text, p, (size_t)n);
    s->text[n] = 0;
    tm__reset_dsp(s);
    tm__start(s);
    return r;
}

int tm_say(tm_synth *s, const char *text)
{
    const char *p;
    int r;
    tm__setmood(s, s->voice.emotion, s->voice.emotion_amount);
    p = tm__tag(s, text ? text : "");
    r = tm_text_to_phonemes(p, s->text, TM_MAX_TEXT);
    tm__reset_dsp(s);
    tm__start(s);
    return r < 0 ? -1 : 0;
}

int tm_length(const tm_synth *s) { return s->all; }
int tm_position(const tm_synth *s) { return s->base + s->t; }
int tm_done(const tm_synth *s) { return s->t >= s->total && s->tpos >= s->tlen; }
void tm_stop(tm_synth *s) { s->t = s->total; s->tpos = s->tlen; s->base = s->all - s->total; s->open = s->round = 0; }
float tm_mouth_open(const tm_synth *s) { return s->open; }
float tm_mouth_round(const tm_synth *s) { return s->round; }

const char *tm_phoneme_now(const tm_synth *s)
{
    const tm_segment *g;
    if (s->t >= s->total || s->nseg == 0) return "";
    g = &s->seg[s->cur];
    return g->ph == 255 ? "" : tm__phon[g->ph].name;
}

#endif /* TINMOUTH_IMPLEMENTATION_DONE */
#endif /* TINMOUTH_IMPLEMENTATION */

/*
  ------------------------------------------------------------------------
  CC0 1.0 Universal - Public Domain Dedication

  To the extent possible under law, the author(s) have dedicated all
  copyright and related and neighboring rights to this software to the
  public domain worldwide. This software is distributed without any
  warranty. See <https://creativecommons.org/publicdomain/zero/1.0/>.
  ------------------------------------------------------------------------
*/
