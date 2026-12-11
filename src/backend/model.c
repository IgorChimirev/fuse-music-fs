#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void model_defaults(music_project_data *p) {
    memset(p, 0, sizeof *p);
    p->bpm=120; p->repeat=4; p->volume=80;
    p->melody_volume=100; p->cutoff_hz=20000; p->revision=1;
    for (int i=0;i<3;i++) { memset(p->drums[i],'.',MUSIC_STEPS); p->drums[i][16]=0; }
    for (int i=0;i<MUSIC_SAMPLE_COUNT;i++) { memset(p->samples[i],'.',MUSIC_STEPS); p->samples[i][16]=0; }
}

static music_status invalid(char *error, size_t n, const char *format, ...) {
    va_list ap; va_start(ap,format); vsnprintf(error,n,format,ap); va_end(ap);
    return MUSIC_INVALID;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) ++s;
    size_t n=strlen(s);
    while(n && isspace((unsigned char)s[n-1])) s[--n]=0;
    return s;
}

static int number(const char *s, int min, int max, int *out) {
    if(!*s) return 0;
    char *end; errno=0; long v=strtol(s,&end,10);
    if(errno || end==s || *end || v<min || v>max) return 0;
    *out=(int)v; return 1;
}

static int pitch(const char *s, int *out) {
    const char *names="C D EF G A B";
    if(!s[0] || !s[1]) return 0;
    const char *key=strchr(names,s[0]);
    if(!key || s[0]==' ') return 0;
    int semitone=(int)(key-names), i=1;
    if(s[i]=='#') { ++semitone; ++i; }
    if(s[i]<'0' || s[i]>'8' || s[i+1]) return 0;
    int midi=(s[i]-'0'+1)*12+semitone;
    if(midi<12 || midi>119) return 0;
    *out=midi; return 1;
}

static music_status notes(music_project_data *p, char *s, char *err, size_t n) {
    music_note parsed[MUSIC_MAX_NOTES]; size_t count=0, line=0;
    char *save=NULL;
    for(char *row=strtok_r(s,"\n",&save); row; row=strtok_r(NULL,"\n",&save)) {
        ++line; row=trim(row); if(!*row) continue;
        char *tokens[4]={0}, *words=NULL; int k=0;
        for(char *w=strtok_r(row," \t\r",&words); w && k<4; w=strtok_r(NULL," \t\r",&words)) tokens[k++]=w;
        if(k!=3 || count==MUSIC_MAX_NOTES)
            return invalid(err,n,"notes line %zu: expected start NOTE duration (max %d notes)",line,MUSIC_MAX_NOTES);
        music_note v;
        if(!number(tokens[0],1,16,&v.start) || !pitch(tokens[1],&v.midi) ||
           !number(tokens[2],1,16,&v.duration) || v.start+v.duration>17)
            return invalid(err,n,"notes line %zu: invalid pitch, step or duration",line);
        for(size_t j=0;j<count;j++) {
            music_note old=parsed[j];
            if(old.midi==v.midi && old.start<v.start+v.duration && v.start<old.start+old.duration)
                return invalid(err,n,"notes line %zu: overlapping notes of the same pitch",line);
        }
        parsed[count++]=v;
    }
    memset(p->notes,0,sizeof p->notes);
    memcpy(p->notes,parsed,count*sizeof *parsed); p->note_count=count;
    return MUSIC_OK;
}

music_status model_write(music_project_data *p, music_field field, const void *data,
                         size_t size, char *err, size_t n) {
    if(n) err[0]=0;
    if(!p || (!data && size) || size>MUSIC_MAX_INPUT || (size && memchr(data,0,size)))
        return invalid(err,n,"invalid text, embedded NUL or input larger than 1 MiB");
    char *copy=malloc(size+1);
    if(!copy) return MUSIC_NO_MEMORY;
    if(size) memcpy(copy,data,size);
    copy[size]=0; char *s=trim(copy);
    music_status result=MUSIC_OK;
    int *dest=NULL, min=0, max=100;
    switch(field) {
        case MUSIC_BPM: dest=&p->bpm; min=30; max=300; break;
        case MUSIC_REPEAT: dest=&p->repeat; min=1; max=256; break;
        case MUSIC_VOLUME: dest=&p->volume; break;
        case MUSIC_MELODY_VOLUME: dest=&p->melody_volume; break;
        case MUSIC_PAN: dest=&p->pan; min=-100; break;
        case MUSIC_CUTOFF_HZ: dest=&p->cutoff_hz; min=20; max=20000; break;
        case MUSIC_REVERB: dest=&p->reverb; break;
        case MUSIC_CHORUS: dest=&p->chorus; break;
        case MUSIC_INSTRUMENT:
            if(!strcmp(s,"piano")) p->instrument=MUSIC_PIANO;
            else if(!strcmp(s,"guitar")) p->instrument=MUSIC_GUITAR;
            else if(!strcmp(s,"bass")) p->instrument=MUSIC_BASS;
            else if(!strcmp(s,"synth")) p->instrument=MUSIC_SYNTH;
            else result=invalid(err,n,"instrument must be piano, guitar, bass or synth");
            break;
        case MUSIC_FILTER:
            if(!strcmp(s,"off")) p->filter=MUSIC_FILTER_OFF;
            else if(!strcmp(s,"lowpass")) p->filter=MUSIC_FILTER_LOWPASS;
            else result=invalid(err,n,"filter must be off or lowpass");
            break;
        case MUSIC_KICK: case MUSIC_SNARE: case MUSIC_HIHAT:
            if(strlen(s)!=16 || strspn(s,"x.")!=16)
                result=invalid(err,n,"drum pattern must contain exactly 16 x or . characters");
            else memcpy(p->drums[field-MUSIC_KICK],s,17);
            break;
        case MUSIC_NOTES: result=notes(p,s,err,n); break;
        case MUSIC_DOG: case MUSIC_FART:
            if(strlen(s)!=16 || strspn(s,"x.")!=16)
                result=invalid(err,n,"sample pattern must contain exactly 16 x or . characters");
            else memcpy(p->samples[field-MUSIC_DOG],s,17);
            break;
        default: result=invalid(err,n,"unknown or read-only field"); break;
    }
    if(dest) {
        int value;
        if(!number(s,min,max,&value)) result=invalid(err,n,"expected integer from %d to %d",min,max);
        else *dest=value;
    }
    free(copy); return result;
}

music_status model_read(const music_project_data *p, music_field f, char **out, size_t *size) {
    static const char *instruments[]={"piano","guitar","bass","synth"};
    static const char *pitches[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    char *text=malloc(MUSIC_MAX_NOTES*24+64); if(!text) return MUSIC_NO_MEMORY;
    int v=0; size_t used=0;
    switch(f) {
        case MUSIC_BPM: v=p->bpm; break;
        case MUSIC_REPEAT: v=p->repeat; break;
        case MUSIC_VOLUME: v=p->volume; break;
        case MUSIC_MELODY_VOLUME: v=p->melody_volume; break;
        case MUSIC_PAN: v=p->pan; break;
        case MUSIC_CUTOFF_HZ: v=p->cutoff_hz; break;
        case MUSIC_REVERB: v=p->reverb; break;
        case MUSIC_CHORUS: v=p->chorus; break;
        case MUSIC_INSTRUMENT: used=(size_t)sprintf(text,"%s\n",instruments[p->instrument]); break;
        case MUSIC_FILTER: used=(size_t)sprintf(text,"%s\n",p->filter==MUSIC_FILTER_OFF?"off":"lowpass"); break;
        case MUSIC_KICK: case MUSIC_SNARE: case MUSIC_HIHAT:
            used=(size_t)sprintf(text,"%s\n",p->drums[f-MUSIC_KICK]); break;
        case MUSIC_DOG: case MUSIC_FART:
            used=(size_t)sprintf(text,"%s\n",p->samples[f-MUSIC_DOG]); break;
        case MUSIC_NOTES:
            for(size_t i=0;i<p->note_count;i++) {
                music_note note=p->notes[i];
                used+=(size_t)sprintf(text+used,"%d %s%d %d\n",note.start,pitches[note.midi%12],note.midi/12-1,note.duration);
            }
            text[used]=0; break;
        default: free(text); return MUSIC_INVALID;
    }
    if(f!=MUSIC_NOTES && !used) used=(size_t)sprintf(text,"%d\n",v);
    *out=text; *size=used; return MUSIC_OK;
}
