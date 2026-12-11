#include "internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
static char error[256];
static music_status put(music_project_data *p, music_field f, const char *s) {
    return model_write(p, f, s, strlen(s), error, sizeof error);
}
int main(void) {
    music_project_data p, before;
    model_defaults(&p);
    REQUIRE(p.bpm == 120 && p.repeat == 4 && p.volume == 80);
    REQUIRE(p.note_count == 0 && !strcmp(p.drums[0], "................"));
    REQUIRE(p.instrument == MUSIC_PIANO && p.filter == MUSIC_FILTER_OFF);
    REQUIRE(!strcmp(p.samples[0],"................") && !strcmp(p.samples[1],"................"));
    REQUIRE(put(&p,MUSIC_DOG,"x.......x.......\n")==MUSIC_OK);
    REQUIRE(put(&p,MUSIC_FART,"x.......x.......")==MUSIC_OK);
    char *sample_text=NULL; size_t sample_size=0;
    REQUIRE(model_read(&p,MUSIC_DOG,&sample_text,&sample_size)==MUSIC_OK);
    REQUIRE(sample_size==17 && !strcmp(sample_text,"x.......x.......\n")); free(sample_text);
    before=p;
    REQUIRE(put(&p,MUSIC_DOG,"x..............")==MUSIC_INVALID);
    REQUIRE(!memcmp(&p,&before,sizeof p));
    REQUIRE(put(&p,MUSIC_FART,"x.......q.......")==MUSIC_INVALID);
    REQUIRE(!memcmp(&p,&before,sizeof p));
    REQUIRE(put(&p, MUSIC_BPM, "100\n") == MUSIC_OK && p.bpm == 100);
    const char *bad_numbers[] = {"", "29", "301", "1e2", "100 junk", "999999999999999999999999", "NaN", "120\n130"};
    for (size_t i=0;i<sizeof bad_numbers/sizeof *bad_numbers;i++) {
        before=p; REQUIRE(put(&p,MUSIC_BPM,bad_numbers[i]) == MUSIC_INVALID);
        REQUIRE(!memcmp(&p,&before,sizeof p));
    }
    const struct {music_field f; const char *good, *bad;} cases[] = {
        {MUSIC_REPEAT,"256","257"}, {MUSIC_VOLUME,"0","101"},
        {MUSIC_MELODY_VOLUME,"100","-1"}, {MUSIC_PAN,"-100","101"},
        {MUSIC_CUTOFF_HZ,"20","20001"}, {MUSIC_REVERB,"100","-1"},
        {MUSIC_CHORUS,"0","101"}, {MUSIC_INSTRUMENT,"guitar","violin"},
        {MUSIC_FILTER,"lowpass","highpass"},
        {MUSIC_KICK,"x...x...x...x...\n","x.............."},
        {MUSIC_SNARE,"....x.......x...","....q.......x..."},
        {MUSIC_HIHAT,"x.x.x.x.x.x.x.x.","x.x.x.x.x.x.x.x.."}
    };
    for(size_t i=0;i<sizeof cases/sizeof *cases;i++) {
        REQUIRE(put(&p,cases[i].f,cases[i].good)==MUSIC_OK); before=p;
        REQUIRE(put(&p,cases[i].f,cases[i].bad)==MUSIC_INVALID);
        REQUIRE(!memcmp(&p,&before,sizeof p));
    }
    REQUIRE(put(&p,MUSIC_NOTES,"1 A3 3\n1 C4 3\n1 E4 3\n4 A3 1\n13 C5 4\n")==MUSIC_OK);
    REQUIRE(p.note_count==5 && p.notes[0].midi==57 && p.notes[1].midi==60);
    const char *bad_notes[]={"0 C4 1", "17 C4 1", "1 C4 0", "15 C4 8",
        "1 H4 1", "1 C9 1", "1 C-1 1", "1 Db4 1", "1 C4 1 extra",
        "1 C4 4\n4 C4 2", "1 C4 2\n1 C4 2", "1 C4", "1 C4 1.5"};
    for(size_t i=0;i<sizeof bad_notes/sizeof *bad_notes;i++) {
        before=p; REQUIRE(put(&p,MUSIC_NOTES,bad_notes[i])==MUSIC_INVALID);
        REQUIRE(!memcmp(&p,&before,sizeof p)); REQUIRE(error[0]);
    }
    REQUIRE(put(&p,MUSIC_NOTES,"1 C0 1\n16 B8 1\n2 F#4 2\n")==MUSIC_OK);
    REQUIRE(p.notes[0].midi==12 && p.notes[1].midi==119 && p.notes[2].midi==66);
    char *text=NULL; size_t size=0;
    REQUIRE(model_read(&p,MUSIC_NOTES,&text,&size)==MUSIC_OK);
    REQUIRE(size==strlen("1 C0 1\n16 B8 1\n2 F#4 2\n"));
    REQUIRE(!strcmp(text,"1 C0 1\n16 B8 1\n2 F#4 2\n")); free(text);
    before=p; char binary[]={'1','2','0',0,'x'};
    REQUIRE(model_write(&p,MUSIC_BPM,binary,sizeof binary,error,sizeof error)==MUSIC_INVALID);
    REQUIRE(!memcmp(&p,&before,sizeof p));
    REQUIRE(put(&p,MUSIC_NOTES,"")==MUSIC_OK && p.note_count==0);
    REQUIRE(model_write(&p,MUSIC_NOTES,NULL,0,error,sizeof error)==MUSIC_OK);
    char *many=malloc(40000); REQUIRE(many);
    const char *pitch_names[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    size_t used=0;
    for(int i=0;i<MUSIC_MAX_NOTES;i++) {
        int midi=12+i/16;
        used+=(size_t)sprintf(many+used,"%d %s%d 1\n",1+i%16,pitch_names[midi%12],midi/12-1);
    }
    REQUIRE(model_write(&p,MUSIC_NOTES,many,used,error,sizeof error)==MUSIC_OK);
    REQUIRE(p.note_count==1024); before=p;
    int midi=12+MUSIC_MAX_NOTES/16;
    used+=(size_t)sprintf(many+used,"1 %s%d 1\n",pitch_names[midi%12],midi/12-1);
    REQUIRE(model_write(&p,MUSIC_NOTES,many,used,error,sizeof error)==MUSIC_INVALID);
    REQUIRE(!memcmp(&p,&before,sizeof p)); free(many);
    char *excess=calloc(MUSIC_MAX_INPUT+1,1); REQUIRE(excess);
    REQUIRE(model_write(&p,MUSIC_NOTES,excess,MUSIC_MAX_INPUT+1,error,sizeof error)==MUSIC_INVALID);
    REQUIRE(!memcmp(&p,&before,sizeof p)); free(excess);
    REQUIRE(put(&p,MUSIC_STATUS,"x")==MUSIC_INVALID);
    puts("model: validation, chords, boundaries, atomic writes and text roundtrip OK");
    return 0;
}
