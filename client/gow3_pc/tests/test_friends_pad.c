/* The list of invitations, answered with a controller (an SDL one without a device), through the game's own pad reads:
 * nothing of it may reach the game, and nothing afterwards until everything has been let go. */
#undef NDEBUG
#include <assert.h>
#include <unistd.h>
#include "../src/runtime_pad.c"
#include "../src/runtime_match_notes.h"

static Gow3Invites shown;
void gow3gpu_invites(const Gow3Invites *view) { shown=*view; }
void gow3gpu_note(const char *text) { (void)text; }
void runtime_match_notes_text(const char *name,const char *english,char *out,size_t size) { (void)name; snprintf(out,size,"%s",english); }
int runtime_match_notes_showing(void) { return 0; }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) { (void)table; (void)count; (void)name; return 0; }
static int capture;
int gow3gpu_overlay_captures_input(void) { return capture; }
unsigned gow3gpu_controls_generation(void) { return 1; }
void gow3gpu_controls_get(Gow3Controls *out) { memset(out,0,sizeof(*out)); out->stick_speed=1; }
void gow3gpu_prompts_set_labels(int set,const char *const *labels,int count) { (void)set; (void)labels; (void)count; }
void gow3gpu_prompts_set_device(int device) { (void)device; }
int gow3gpu_mouse_take(float *dx,float *dy,unsigned *buttons) { *dx=*dy=0; *buttons=0; return 0; }
int gow3gpu_mouse_take_look(float *dx,float *dy) { *dx=*dy=0; return 0; }
int gow3gpu_mouse_look_recent(void) { return 0; }
unsigned gow3gpu_mouse_look_calls(void) { return 0; }
void gow3gpu_mouse_look_pause(int paused) { (void)paused; }
void gow3gpu_mouse_inject(float dx,float dy) { (void)dx; (void)dy; }
void runtime_gamesettings_tick(void) {}
float gow3gpu_controls_mouse_aim_sens(void) { return 1; }
int gow3gpu_controls_mouse_invert_x(void) { return 0; }
float gow3gpu_controls_mouse_vertical(void) { return 1; }
int gow3gpu_controls_vibration(void) { return 0; }
int runtime_mouselook_aim_recent(void) { return 0; }
int runtime_mouselook_camera_recent(void) { return 0; }
void runtime_mouselook_set_stick_boost(float boost) { (void)boost; }

static SDL_Joystick *stick;
static char base[600];
static void file(const char *suffix,const char *text) {
    char path[700]; snprintf(path,sizeof path,"%s%s",base,suffix);
    FILE *f=fopen(path,"wb"); assert(f); fputs(text,f); fclose(f);
}
static void asked(const char *text) { /* takes what the game has asked for, like the helper */
    char path[700],got[64]=""; snprintf(path,sizeof path,"%s.ask",base);
    gow3_friends_tick(1);
    FILE *f=fopen(path,"rb");
    if (f) { got[fread(got,1,63,f)]=0; fclose(f); unlink(path); }
    if (strcmp(got,text)) { printf("asked '%s', not '%s'\n",got,text); assert(0); }
}
static void second(void) { for (int i=0;i<10;++i) gow3_friends_tick(1); }
static PadData hold(int button,bool down) {
    PadData d;
    assert(SDL_SetJoystickVirtualButton(stick,button,down));
    SDL_UpdateJoysticks(); SDL_UpdateGamepads();
    assert(pad_read_state(1,&d)==0);
    return d;
}
static PadData lean(int y) {
    PadData d;
    assert(SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_LEFTY,(int16_t)y));
    SDL_UpdateJoysticks(); SDL_UpdateGamepads();
    assert(pad_read_state(1,&d)==0);
    return d;
}
static void quiet(PadData d) { assert(!d.buttons && d.left_x==128 && d.left_y==128 && !d.touch_count && !d.l2); }
static void tap(int button) { quiet(hold(button,true)); quiet(hold(button,false)); }
static void open_list(void) { /* as the game does it: OPTIONS is still held */
    unsigned char param[0x90]={0}; param[0x34]=2;
    assert(hold(SDL_GAMEPAD_BUTTON_START,true).buttons==BTN_OPTIONS);
    assert(gow3_friends_send_open(param)==1);
    quiet(hold(SDL_GAMEPAD_BUTTON_START,true));
    assert(!gow3_friends_window_done() && shown.open);
    quiet(hold(SDL_GAMEPAD_BUTTON_START,false));
    assert(shown.open);
}

int main(void) {
    const char *tmp=getenv("TEMP") ? getenv("TEMP") : "/tmp";
    snprintf(base,sizeof base,"%s/friends-pad-%d",tmp,(int)getpid());
    _putenv_s("GOW3_FRIENDS","1"); _putenv_s("GOW3_PARTY_FILE",base);
    static unsigned char image[0x1540000]; wchar_t wide[600]; mbstowcs(wide,base,600);
    gow3_friends_start(image,wide);
    _putenv_s("SDL_VIDEODRIVER","dummy");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,"0x1d50/0x6189");
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMEPAD));
    SDL_VirtualJoystickDesc desc; SDL_INIT_INTERFACE(&desc);
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD; desc.naxes=SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1; desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;
    desc.name="Stragglers test controller"; desc.vendor_id=0x1d50; desc.product_id=0x6189;
    const SDL_JoystickID id=SDL_AttachVirtualJoystick(&desc);
    assert(id && (stick=SDL_OpenJoystick(id)));
    assert(pad_init()==0 && pad_open(1,0,0,NULL)==1);
    quiet(lean(0));

    /* The game gets its buttons as long as no list is open. */
    assert(hold(SDL_GAMEPAD_BUTTON_SOUTH,true).buttons==BTN_CROSS && !hold(SDL_GAMEPAD_BUTTON_SOUTH,false).buttons);

    /* Down, then accept: the game sees nothing while it is open, and not the cross that is still held. */
    file(".invites","1a Anna\n2b Ben\n3c Clara\n"); second();
    open_list(); assert(shown.count==3 && shown.selected==0 && !strcmp(shown.names[1],"Ben"));
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN); assert(shown.selected==1);
    quiet(hold(SDL_GAMEPAD_BUTTON_SOUTH,true));
    assert(!shown.open && gow3_friends_window_done());
    quiet(hold(SDL_GAMEPAD_BUTTON_SOUTH,true)); quiet(hold(SDL_GAMEPAD_BUTTON_EAST,true));
    quiet(hold(SDL_GAMEPAD_BUTTON_SOUTH,false)); /* circle is still down */
    quiet(hold(SDL_GAMEPAD_BUTTON_EAST,false));
    assert(hold(SDL_GAMEPAD_BUTTON_SOUTH,true).buttons==BTN_CROSS); hold(SDL_GAMEPAD_BUTTON_SOUTH,false);
    asked("accept 2b\n"); asked("");

    /* Up goes round, square declines and the list stays; the stick works too. The answered ones are gone at once. */
    open_list(); assert(shown.count==2);
    tap(SDL_GAMEPAD_BUTTON_DPAD_UP); assert(shown.selected==1 && !strcmp(shown.names[1],"Clara"));
    quiet(lean(-32000)); assert(shown.selected==0); quiet(lean(-32000)); assert(shown.selected==0); quiet(lean(0));
    tap(SDL_GAMEPAD_BUTTON_WEST); assert(shown.open && shown.count==1 && !strcmp(shown.names[0],"Clara"));
    asked("decline 1a\n"); second(); assert(shown.count==1);
    /* A new one in front of the marked one: the mark stays with Clara. */
    file(".invites","4d Dora\n3c Clara\n"); second(); assert(shown.count==2 && shown.selected==1);
    /* Closed with the stick held down: it does not move the menu behind. */
    quiet(lean(32000)); quiet(hold(SDL_GAMEPAD_BUTTON_EAST,true)); assert(!shown.open);
    quiet(hold(SDL_GAMEPAD_BUTTON_EAST,false)); quiet(lean(32000)); quiet(lean(0));
    assert(lean(32000).left_y>200); lean(0);
    asked("");

    /* Nothing waiting: the buttons for an answer do nothing, back and OPTIONS close it. */
    file(".invites",""); second();
    open_list(); assert(!shown.count && !strcmp(shown.empty,"No invitations"));
    tap(SDL_GAMEPAD_BUTTON_SOUTH); tap(SDL_GAMEPAD_BUTTON_WEST); tap(SDL_GAMEPAD_BUTTON_DPAD_UP); assert(shown.open);
    tap(SDL_GAMEPAD_BUTTON_START); assert(!shown.open); asked("");
    open_list(); tap(SDL_GAMEPAD_BUTTON_EAST); assert(!shown.open);

    /* The settings menu over the open list: the button that closes it is not an answer to the invitation, in any order of
     * samples, nor is another one as long as that is down. The stick held over from the menu does not move the mark. */
    file(".invites","5e Emil\n6f Fritz\n"); second();
    static const int closing[]={SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_WEST,SDL_GAMEPAD_BUTTON_EAST,SDL_GAMEPAD_BUTTON_START};
    for (int i=0;i<4;++i) for (int seen=0;seen<2;++seen) {
        open_list(); assert(shown.count==2 && shown.selected==0);
        capture=1;
        quiet(lean(0));
        if (seen) quiet(hold(closing[i],true)); /* down already while the menu is open, or only after its last sample */
        else { assert(SDL_SetJoystickVirtualButton(stick,closing[i],true)); SDL_UpdateJoysticks(); SDL_UpdateGamepads(); }
        capture=0;
        for (int k=0;k<3;++k) quiet(hold(closing[i],true));
        quiet(hold(SDL_GAMEPAD_BUTTON_DPAD_DOWN,true)); quiet(hold(SDL_GAMEPAD_BUTTON_DPAD_DOWN,false));
        assert(shown.open && shown.count==2 && shown.selected==0);
        quiet(hold(closing[i],false)); assert(shown.open);
        tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN); assert(shown.selected==1); /* and it works again */
        tap(SDL_GAMEPAD_BUTTON_EAST); assert(!shown.open);
    }
    open_list(); capture=1; quiet(lean(32000)); capture=0; quiet(lean(32000)); assert(shown.selected==0);
    quiet(lean(0)); quiet(lean(32000)); assert(shown.selected==1); quiet(lean(0));
    /* The other way round: the list closes, then the menu opens and closes while cross is still down. */
    quiet(hold(SDL_GAMEPAD_BUTTON_EAST,true)); capture=1; quiet(hold(SDL_GAMEPAD_BUTTON_EAST,true)); capture=0;
    quiet(hold(SDL_GAMEPAD_BUTTON_EAST,true)); quiet(hold(SDL_GAMEPAD_BUTTON_EAST,false));
    assert(hold(SDL_GAMEPAD_BUTTON_EAST,true).buttons==BTN_CIRCLE); hold(SDL_GAMEPAD_BUTTON_EAST,false);
    asked(""); file(".invites",""); second();

    /* In a match it does not open, and one that begins closes it. */
    open_list();
    for (int i=0;i<10;++i) gow3_friends_tick(2);
    assert(!shown.open && gow3_friends_window_done());
    unsigned char param[0x90]={0}; param[0x34]=2;
    assert(!gow3_friends_send_open(param));

    for (int i=0;i<2;++i) { char path[700]; snprintf(path,sizeof path,"%s%s",base,i ? ".ask" : ".invites"); unlink(path); }
    puts("friends with a controller: ok");
    return 0;
}
// Stragglers Online changes on 2026-12-29. See CHANGES.md.
