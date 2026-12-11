#define _POSIX_C_SOURCE 200809L
#include "music_backend.h"
#include "test_support.h"
#include <math.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); exit(1); } } while(0)
static music_backend *b;
static music_project_id id;
static music_status put(music_field f,const char *s) { return music_project_write(b,id,f,s,strlen(s)); }
static music_project_status wait_stopped(void) {
    music_project_status status={0}; struct timespec pause={0,10000000};
    for(int i=0;i<3000;i++) {
        CHECK(music_project_get_status(b,id,&status)==MUSIC_OK);
        if(status.state==MUSIC_STOPPED) return status;
        nanosleep(&pause,NULL);
    }
    CHECK(!"worker timeout"); return status;
}
static short *render(sf_count_t expected, int *peak) {
    CHECK(music_project_export(b,id)==MUSIC_OK);
    music_project_status status=wait_stopped();
    if(status.last_error!=MUSIC_OK) fprintf(stderr,"export: %s\n",status.diagnostic);
    CHECK(status.last_error==MUSIC_OK && status.export_state==MUSIC_EXPORT_READY);
    int fd=-1; uint64_t bytes=0;
    CHECK(music_project_open_result(b,id,&fd,&bytes)==MUSIC_OK);
    SF_INFO info={0}; SNDFILE *file=sf_open_fd(fd,SFM_READ,&info,1); CHECK(file);
    CHECK(info.frames==expected && info.samplerate==44100 && info.channels==2);
    CHECK((info.format&SF_FORMAT_SUBMASK)==SF_FORMAT_PCM_16);
    CHECK(bytes>=(uint64_t)expected*4);
    short *samples=calloc((size_t)expected*2,sizeof *samples); CHECK(samples);
    CHECK(sf_readf_short(file,samples,expected)==expected); CHECK(sf_close(file)==0);
    *peak=0;
    for(sf_count_t i=0;i<expected*2;i++) if(abs((int)samples[i])>*peak) *peak=abs((int)samples[i]);
    return samples;
}
int main(int argc,char **argv) {
    CHECK(argc==2);
    music_backend_options options={.data_dir=test_state_dir(),.soundfont=argv[1]};
    CHECK(music_backend_create(&options,&b)==MUSIC_OK);
    CHECK(music_project_create(b,"first",&id)==MUSIC_OK);
    CHECK(put(MUSIC_BPM,"100")==MUSIC_OK);
    CHECK(put(MUSIC_INSTRUMENT,"guitar")==MUSIC_OK);
    CHECK(put(MUSIC_KICK,"x.....x.x..x....")==MUSIC_OK);
    CHECK(put(MUSIC_SNARE,"....x.......x...")==MUSIC_OK);
    CHECK(put(MUSIC_HIHAT,"x.x.xx..x.x.x.xx")==MUSIC_OK);
    const char *notes="1 A2 8\n1 A3 3\n1 C4 3\n1 E4 3\n1 E5 2\n3 G5 1\n4 A5 1\n"
        "5 A3 2\n5 C4 2\n5 E4 2\n5 G5 2\n7 E5 1\n8 D5 1\n9 G2 8\n9 G3 3\n9 B3 3\n"
        "9 D4 3\n9 B4 2\n11 D5 1\n12 E5 1\n13 G3 2\n13 B3 2\n13 D4 2\n13 G5 2\n15 E5 1\n16 D5 1\n";
    CHECK(put(MUSIC_NOTES,notes)==MUSIC_OK);
    music_project_data data; CHECK(music_project_get(b,id,&data)==MUSIC_OK && data.note_count==26);
    int peak; short *samples=render(423360,&peak); CHECK(peak>100); free(samples);
    int old_fd; uint64_t old_bytes;
    CHECK(music_project_open_result(b,id,&old_fd,&old_bytes)==MUSIC_OK);
    CHECK(put(MUSIC_REPEAT,"1")==MUSIC_OK);
    music_project_status status;
    CHECK(music_project_get_status(b,id,&status)==MUSIC_OK && status.export_state==MUSIC_EXPORT_STALE);
    samples=render(105840,&peak); CHECK(peak>100); free(samples);
    SF_INFO old_info={0}; SNDFILE *old=sf_open_fd(old_fd,SFM_READ,&old_info,1);
    CHECK(old && old_info.frames==423360); CHECK(sf_close(old)==0);
    /* Quiet mixer must silence all tracks, including drums and effects. */
    CHECK(put(MUSIC_VOLUME,"0")==MUSIC_OK);
    CHECK(put(MUSIC_REVERB,"80")==MUSIC_OK && put(MUSIC_CHORUS,"60")==MUSIC_OK);
    samples=render(105840,&peak); CHECK(peak<=1); free(samples);
    CHECK(put(MUSIC_VOLUME,"80")==MUSIC_OK);
    CHECK(put(MUSIC_REVERB,"0")==MUSIC_OK && put(MUSIC_CHORUS,"0")==MUSIC_OK);
    CHECK(put(MUSIC_KICK,"................")==MUSIC_OK);
    CHECK(put(MUSIC_SNARE,"................")==MUSIC_OK);
    CHECK(put(MUSIC_HIHAT,"................")==MUSIC_OK);
    CHECK(put(MUSIC_NOTES,"5 C5 4\n")==MUSIC_OK);
    const char *instruments[]={"piano","guitar","bass","synth"};
    for(int k=0;k<4;k++) {
        CHECK(put(MUSIC_INSTRUMENT,instruments[k])==MUSIC_OK);
        samples=render(105840,&peak); CHECK(peak>100);
        for(int i=0;i<26460*2;i++) CHECK(abs((int)samples[i])<=1);
        free(samples);
    }
    /* Attenuation and panning affect the melody, not just accepted text. */
    CHECK(put(MUSIC_NOTES,"1 C6 16")==MUSIC_OK);
    CHECK(put(MUSIC_PAN,"-100")==MUSIC_OK);
    samples=render(105840,&peak); double left=0,right=0;
    for(int i=0;i<105840;i++) { left+=abs(samples[2*i]); right+=abs(samples[2*i+1]); }
    CHECK(left>right*10); free(samples);
    CHECK(put(MUSIC_PAN,"0")==MUSIC_OK);
    samples=render(105840,&peak); double dry=0;
    for(int i=0;i<211680;i++) dry+=abs(samples[i]);
    free(samples);
    CHECK(put(MUSIC_FILTER,"lowpass")==MUSIC_OK && put(MUSIC_CUTOFF_HZ,"200")==MUSIC_OK);
    samples=render(105840,&peak); double filtered=0;
    for(int i=0;i<211680;i++) filtered+=abs(samples[i]);
    free(samples);
    CHECK(filtered<dry*0.3);
    CHECK(put(MUSIC_NOTES,"")==MUSIC_OK && put(MUSIC_HIHAT,"x.x.x.x.x.x.x.x.")==MUSIC_OK);
    samples=render(105840,&peak); double filtered_drums=0;
    for(int i=0;i<211680;i++) filtered_drums+=abs(samples[i]);
    free(samples);
    CHECK(put(MUSIC_FILTER,"off")==MUSIC_OK);
    samples=render(105840,&peak); double dry_drums=0;
    for(int i=0;i<211680;i++) dry_drums+=abs(samples[i]);
    free(samples);
    CHECK(filtered_drums>dry_drums*0.95 && filtered_drums<dry_drums*1.05);
    CHECK(put(MUSIC_HIHAT,"................")==MUSIC_OK);
    CHECK(put(MUSIC_NOTES,"1 C4 1")==MUSIC_OK);
    CHECK(put(MUSIC_INSTRUMENT,"piano")==MUSIC_OK);
    samples=render(105840,&peak); double dry_tail=0;
    for(int i=66150*2;i<211680;i++) dry_tail+=abs(samples[i]);
    free(samples);
    CHECK(put(MUSIC_REVERB,"60")==MUSIC_OK);
    samples=render(105840,&peak); double wet_tail=0;
    for(int i=66150*2;i<211680;i++) wet_tail+=abs(samples[i]);
    free(samples); CHECK(wet_tail>dry_tail+1000);
    CHECK(put(MUSIC_REVERB,"0")==MUSIC_OK);
    CHECK(put(MUSIC_NOTES,"1 C4 16")==MUSIC_OK);
    short *without_chorus=render(105840,&peak);
    CHECK(put(MUSIC_CHORUS,"60")==MUSIC_OK);
    samples=render(105840,&peak); double chorus_difference=0;
    for(int i=0;i<211680;i++) chorus_difference+=abs((int)samples[i]-without_chorus[i]);
    free(samples); free(without_chorus); CHECK(chorus_difference>10000);
    CHECK(put(MUSIC_CHORUS,"0")==MUSIC_OK);
    CHECK(put(MUSIC_MELODY_VOLUME,"0")==MUSIC_OK);
    samples=render(105840,&peak); CHECK(peak<=1); free(samples);
    CHECK(put(MUSIC_KICK,"x...x...x...x...")==MUSIC_OK);
    samples=render(105840,&peak); CHECK(peak>100); free(samples);
    CHECK(put(MUSIC_BPM,"130")==MUSIC_OK && put(MUSIC_REPEAT,"3")==MUSIC_OK);
    samples=render(244246,&peak); CHECK(peak>100); free(samples);
    music_backend_destroy(b);
    puts("audio: 26-note example, exact WAV, presets, scheduling, mixer and melody-only filter OK");
    return 0;
}
