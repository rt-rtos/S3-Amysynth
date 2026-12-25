#include "sdkconfig.h"

#if CONFIG_DEV_SERIAL_HARNESS

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <inttypes.h>

#include "esp_app_desc.h"
#include "esp_idf_version.h"
#include "esp_heap_caps.h"

#include "harness.h"
#include "amy.h"
#include "amy_helpers.h"
#include "sequencer_core.h"
#include "synth_ui.h"
#include "lfo_bank.h"
#include "synth_slots.h"
#include "sequencer.h"
#if CONFIG_SYNTH_PROJECT_STORE
#include "project_templates.h"
#endif
#include "dropout_stats.h"
#include "render_stats.h"
#include "usb_device_uac.h"

#define COMMAND_PREFIX   "H>"
#define REPLY_PREFIX     "H< "
#define REPLY_MAX        (HARNESS_LINE_MAX + 32)

typedef struct {
    const harness_hooks_t *hooks;
    char                  *args;
    harness_reply_fn       reply;
} request_t;

typedef struct {
    const char *name;
    void      (*run)(const request_t *req);
} command_t;

static void replyf(const request_t *req, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void replyf(const request_t *req, const char *fmt, ...)
{
    char line[REPLY_MAX] = REPLY_PREFIX;
    const size_t prefix_length = strlen(REPLY_PREFIX);
    va_list values;
    va_start(values, fmt);
    vsnprintf(line + prefix_length, sizeof(line) - prefix_length, fmt, values);
    va_end(values);
    req->reply(line);
}

static inline void reply_not_compiled_in(const request_t *req, const char *feature)
{
    replyf(req, "err %s not compiled in", feature);
}

static char *split_out_arg(char *args, const char *key)
{
    size_t key_length = strlen(key);
    for (char *token = strtok(args, " "); token != NULL; token = strtok(NULL, " ")) {
        if (strncmp(token, key, key_length) == 0 && token[key_length] == '=') {
            return token + key_length + 1;
        }
    }
    return NULL;
}

static void cmd_sys_echo(const request_t *req)
{
    replyf(req, "ok %s", req->args);
}

static void cmd_sys_build(const request_t *req)
{
    const esp_app_desc_t *app = esp_app_get_description();
    replyf(req, "ok fw=%s proj=%s idf=%s", app->version, app->project_name,
           esp_get_idf_version());
}

static void cmd_st_heap(const request_t *req)
{
    replyf(req, "ok internal=%u largest=%u min=%u psram=%u",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void cmd_st_drop(const request_t *req)
{
    dropout_stats_t drops;
    dropout_stats_get(&drops);
    replyf(req, "ok wire_zlp=%" PRIu32
           " ring_overrun=%" PRIu32 " render_overrun=%" PRIu32,
           drops.wire_zlp, drops.ring_overrun, drops.render_overrun);
}

#define PHASE_UNKNOWN (-1.0f)

static float read_carrier_phase(uint8_t lfo_synth)
{
    float phase = PHASE_UNKNOWN;
    amy_grab_lock();
    uint16_t carrier_osc = synth_first_osc[lfo_synth];
    if (AMY_IS_SET(carrier_osc) && carrier_osc < AMY_OSCS && synth[carrier_osc] != NULL)
        phase = P2F(synth[carrier_osc]->phase);
    amy_release_lock();
    return phase;
}

static void cmd_st_lfobank(const request_t *req)
{
    unsigned entries_used = 0;
    for (int entry = 0; entry < LFO_SYNTH_COUNT; entry++) {
        uint16_t refs;
        bool awaiting_free;
        seq_lfo_t source;
        uint8_t lfo_synth = lfo_bank_info((uint8_t)entry, &refs, &awaiting_free, &source);
        if (lfo_synth == LFO_BANK_NONE) continue;
        printf("LFOBANK %u refs=%u pending=%d wave=%u rate=%u wob=%u,%u,%u"
               " phase=%.4f\n",
               (unsigned)lfo_synth, (unsigned)refs, awaiting_free ? 1 : 0,
               (unsigned)source.wave, (unsigned)source.rate, (unsigned)source.wobble_rate,
               (unsigned)source.wobble_depth, (unsigned)source.wobble_reach,
               (double)read_carrier_phase(lfo_synth));
        entries_used++;
    }
    replyf(req, "ok n=%u tick=%" PRIu32 " base=%" PRIu32, entries_used, sequencer_ticks(),
           sequencer_core_first_bar_tick());
}

#if CONFIG_AMYSYNTH_DROPOUT_TS
static void cmd_st_uacpull(const request_t *req)
{
    enum { FRAMES_SERVICED, PULLS_SKIPPED_NO_ROOM, PULLS, BYTES_PULLED, NUM_PULL_STATS };
    uint32_t stats[NUM_PULL_STATS];
    int64_t time_us;
    if (uac_device_get_pull_stats(stats, &time_us) != ESP_OK) {
        replyf(req, "err pull stats unavailable");
        return;
    }
    replyf(req, "ok t_us=%lld preload=%" PRIu32 " skip_room=%" PRIu32
           " pull=%" PRIu32 " bytes=%" PRIu32,
           (long long)time_us, stats[FRAMES_SERVICED], stats[PULLS_SKIPPED_NO_ROOM],
           stats[PULLS], stats[BYTES_PULLED]);
}

static void cmd_st_dropts(const request_t *req)
{
    static int64_t s_zlp_times_us[DROPOUT_ZLP_TIMES_KEPT];
    uint32_t total;
    uint32_t count = dropout_copy_zlp_times(s_zlp_times_us, &total);
    for (uint32_t i = 0; i < count; i++) {
        printf("DROPTS %" PRIu32 " %lld\n", total - count + i, (long long)s_zlp_times_us[i]);
    }
    replyf(req, "ok seq=%" PRIu32 " n=%" PRIu32 " ring=%d", total, count, DROPOUT_ZLP_TIMES_KEPT);
}
#else
static void cmd_st_uacpull(const request_t *req) { reply_not_compiled_in(req, "dropout ts"); }
static void cmd_st_dropts(const request_t *req)  { reply_not_compiled_in(req, "dropout ts"); }
#endif

static void cmd_st_render(const request_t *req)
{
#if CONFIG_AMYSYNTH_RENDER_STATS
    render_stats_report();
    replyf(req, "ok");
#else
    reply_not_compiled_in(req, "render_stats");
#endif
}

static void cmd_st_seqdump(const request_t *req)
{
#if CONFIG_SYNTH_DEV_MENU
    sequencer_core_dump_state();
    replyf(req, "ok");
#else
    reply_not_compiled_in(req, "dev menu");
#endif
}

static bool parse_button_action(const char *text, harness_btn_act_t *action)
{
    if      (strcmp(text, "down")  == 0) *action = HARNESS_BTN_DOWN;
    else if (strcmp(text, "up")    == 0) *action = HARNESS_BTN_UP;
    else if (strcmp(text, "click") == 0) *action = HARNESS_BTN_CLICK;
    else if (strcmp(text, "long")  == 0) *action = HARNESS_BTN_LONG;
    else return false;
    return true;
}

static void cmd_in_btn(const request_t *req)
{
    if (req->hooks == NULL || req->hooks->inject_button == NULL) {
        replyf(req, "err no button hook");
        return;
    }
    char args_copy[HARNESS_LINE_MAX];
    strlcpy(args_copy, req->args, sizeof(args_copy));
    const char *button_id = split_out_arg(args_copy, "id");
    const char *action_name = split_out_arg(req->args, "act");
    if (button_id == NULL || action_name == NULL) {
        replyf(req, "err usage: in.btn id=<n> act=down|up|click|long");
        return;
    }
    harness_btn_act_t action;
    if (!parse_button_action(action_name, &action)) {
        replyf(req, "err bad act '%s'", action_name);
        return;
    }
    req->hooks->inject_button(atoi(button_id), action);
    replyf(req, "ok");
}

static void cmd_in_enc(const request_t *req)
{
    if (req->hooks == NULL || req->hooks->inject_encoder_steps == NULL) {
        replyf(req, "err no encoder hook");
        return;
    }
    const char *delta = split_out_arg(req->args, "delta");
    if (delta == NULL) {
        replyf(req, "err usage: in.enc delta=<n>");
        return;
    }
    long steps = strtol(delta, NULL, 10);
    if (steps == 0) {
        replyf(req, "err zero delta");
        return;
    }
    req->hooks->inject_encoder_steps(steps);
    replyf(req, "ok");
}

static void cmd_tr_play(const request_t *req)
{
    sequencer_core_set_playing(true);
    replyf(req, "ok");
}

static void cmd_tr_stop(const request_t *req)
{
    sequencer_core_set_playing(false);
    replyf(req, "ok");
}

static void cmd_tr_bpm(const request_t *req)
{
    const char *new_bpm = strtok(req->args, " ");
    if (new_bpm != NULL) {
        long bpm = strtol(new_bpm, NULL, 10);
        if (bpm <= 0 || bpm > UINT16_MAX) {
            replyf(req, "err bad bpm");
            return;
        }
        sequencer_core_set_bpm((uint16_t)bpm);
    }
    replyf(req, "ok bpm=%u", (unsigned)sequencer_core_get_bpm());
}

static void cmd_amy_wire(const request_t *req)
{
    if (*req->args == '\0') {
        replyf(req, "err empty message");
        return;
    }
    amy_event *event = amy_helpers_event_begin();
    amy_parse_message(req->args, event);
    amy_helpers_event_send(event);
    replyf(req, "ok");
}

#define NO_BASE_OSC UINT16_MAX

typedef struct {
    uint16_t voice;
    uint16_t base_osc;
    uint16_t mod_source[NUM_MOD_SOURCES];
} voice_info_t;

static void read_voice_info(uint16_t voice, voice_info_t *info)
{
    info->voice = voice;
    if (!amy_voice_base_osc(voice, &info->base_osc)) info->base_osc = NO_BASE_OSC;
    const struct synthinfo *osc = info->base_osc != NO_BASE_OSC ? synth[info->base_osc] : NULL;
    for (int i = 0; i < NUM_MOD_SOURCES; i++) {
        if (osc != NULL) info->mod_source[i] = osc->mod_source[i];
        else             AMY_UNSET(info->mod_source[i]);
    }
}

static int osc_or_minus_one(uint16_t osc)
{
    return AMY_IS_SET(osc) ? (int)osc : -1;
}

static void cmd_amy_voices(const request_t *req)
{
    const char *synth_number = split_out_arg(req->args, "synth");
    if (synth_number == NULL) {
        replyf(req, "err need synth=<n>");
        return;
    }
    uint16_t voices[MAX_VOICES_PER_INSTRUMENT];
    voice_info_t info[MAX_VOICES_PER_INSTRUMENT];
    amy_grab_lock();
    int num_voices = instrument_get_num_voices((int)strtol(synth_number, NULL, 10), voices);
    for (int i = 0; i < num_voices; i++) read_voice_info(voices[i], &info[i]);
    amy_release_lock();

    for (int i = 0; i < num_voices; i++) {
        printf("VOICE %u %u L=%d,%d\n", (unsigned)info[i].voice, (unsigned)info[i].base_osc,
               osc_or_minus_one(info[i].mod_source[0]), osc_or_minus_one(info[i].mod_source[1]));
    }
    replyf(req, "ok n=%d", num_voices);
}

#if CONFIG_SYNTH_PROJECT_STORE
static void trim_trailing_spaces(char *text)
{
    for (size_t length = strlen(text); length > 0 && text[length - 1] == ' '; length--) {
        text[length - 1] = '\0';
    }
}

static void list_templates(const request_t *req)
{
    size_t count = project_templates_count();
    for (size_t i = 0; i < count; i++) {
        printf("TPL %u %s\n", (unsigned)i, project_templates_name(i));
    }
    replyf(req, "ok n=%u", (unsigned)count);
}

static bool find_template(const char *index_or_name, size_t *index)
{
    size_t count = project_templates_count();
    char *after_number;
    *index = (size_t)strtoul(index_or_name, &after_number, 10);
    bool is_number = *after_number == '\0';
    if (!is_number) {
        for (*index = 0; *index < count; (*index)++) {
            if (strcasecmp(index_or_name, project_templates_name(*index)) == 0) break;
        }
    }
    return *index < count;
}

static void cmd_pr_tpl(const request_t *req)
{
    trim_trailing_spaces(req->args);
    if (*req->args == '\0') {
        list_templates(req);
        return;
    }
    size_t index;
    if (!find_template(req->args, &index)) {
        replyf(req, "err unknown template '%s'", req->args);
        return;
    }
    if (!synth_ui_projects_request_template(index)) {
        replyf(req, "err a load or save is queued");
        return;
    }
    replyf(req, "ok tpl=%u %s", (unsigned)index, project_templates_name(index));
}
#else
static void cmd_pr_tpl(const request_t *req) { reply_not_compiled_in(req, "project store"); }
#endif

static const command_t s_commands[] = {
    { "sys.echo",   cmd_sys_echo },
    { "sys.build",  cmd_sys_build },
    { "st.heap",    cmd_st_heap },
    { "st.drop",    cmd_st_drop },
    { "st.lfobank", cmd_st_lfobank },
    { "st.uacpull", cmd_st_uacpull },
    { "st.dropts",  cmd_st_dropts },
    { "st.render",  cmd_st_render },
    { "st.seqdump", cmd_st_seqdump },
    { "tr.play",    cmd_tr_play },
    { "tr.stop",    cmd_tr_stop },
    { "tr.bpm",     cmd_tr_bpm },
    { "pr.tpl",     cmd_pr_tpl },
    { "amy.wire",   cmd_amy_wire },
    { "amy.voices", cmd_amy_voices },
    { "in.btn",     cmd_in_btn },
    { "in.enc",     cmd_in_enc },
};

static const command_t *find_command(const char *name)
{
    for (size_t i = 0; i < sizeof(s_commands) / sizeof(s_commands[0]); i++) {
        if (strcmp(name, s_commands[i].name) == 0) return &s_commands[i];
    }
    return NULL;
}

static char *split_off_args(char *command_line)
{
    char *space = strchr(command_line, ' ');
    if (space == NULL) return command_line + strlen(command_line);
    *space = '\0';
    return space + 1;
}

void harness_exec(const harness_hooks_t *hooks, const char *cmdline,
                  harness_reply_fn reply)
{
    request_t req = { .hooks = hooks, .reply = reply };
    char line[HARNESS_LINE_MAX];
    if (strlcpy(line, cmdline, sizeof(line)) >= sizeof(line)) {
        replyf(&req, "err line too long");
        return;
    }

    char *name = line;
    if (strncmp(name, COMMAND_PREFIX, strlen(COMMAND_PREFIX)) == 0) name += strlen(COMMAND_PREFIX);
    name += strspn(name, " ");
    if (*name == '\0') return;
    req.args = split_off_args(name);

    const command_t *command = find_command(name);
    if (command == NULL) {
        replyf(&req, "err unknown cmd '%s'", name);
        return;
    }
    command->run(&req);
}

#endif
