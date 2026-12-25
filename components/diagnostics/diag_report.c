#include "diag_report.h"
#include "render_stats.h"
#include "rtos_stats.h"
#include "amy_profile.h"
#include "esp_log.h"

static const char *TAG = "diag";

#define MAX_REPORTERS               12
#define DEFAULT_REPORT_INTERVAL_MS  5000

typedef struct {
    const char       *name;
    diag_reporter_fn  report;
} reporter_t;

static reporter_t s_reporters[MAX_REPORTERS];
static uint8_t s_num_reporters = 0;

bool diag_register_reporter(const char *static_name, diag_reporter_fn report)
{
    if (report == NULL) return false;
    if (s_num_reporters >= MAX_REPORTERS) {
        ESP_LOGW(TAG, "reporter table full (%d), dropping '%s'",
                 MAX_REPORTERS, static_name ? static_name : "?");
        return false;
    }
    s_reporters[s_num_reporters].name   = static_name ? static_name : "?";
    s_reporters[s_num_reporters].report = report;
    s_num_reporters++;
    return true;
}

void diag_init(void)
{
#if CONFIG_AMYSYNTH_RENDER_STATS
    diag_register_reporter("render", render_stats_report);
#endif
#if CONFIG_AMYSYNTH_RTOS_STATS
    diag_register_reporter("rtos", rtos_stats_report);
#endif
#if AMY_PROFILE_ENABLED
    diag_register_reporter("amy-profile", amy_profile_report);
#endif

    if (s_num_reporters == 0) {
        ESP_LOGD(TAG, "no diagnostics enabled");
        return;
    }
    for (uint8_t i = 0; i < s_num_reporters; i++) {
        ESP_LOGI(TAG, "reporter %u: %s", i, s_reporters[i].name);
    }
}

void diag_report_all(void)
{
    for (uint8_t i = 0; i < s_num_reporters; i++) {
        s_reporters[i].report();
    }
}

uint32_t diag_report_interval_ms(void)
{
#if CONFIG_AMYSYNTH_RTOS_STATS
    return CONFIG_AMYSYNTH_RTOS_STATS_PERIOD_MS;
#elif AMY_PROFILE_ENABLED
    return CONFIG_AMY_PROFILE_INTERVAL_MS;
#else
    return DEFAULT_REPORT_INTERVAL_MS;
#endif
}
