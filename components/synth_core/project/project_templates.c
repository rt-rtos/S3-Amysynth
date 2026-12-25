#include "sdkconfig.h"

#if CONFIG_SYNTH_PROJECT_STORE

#include "project/project_templates.h"
#include "project/project_snapshot.h"
#include "project_store.h"
#include "esp_log.h"

static const char *TAG = "project_templates";

extern const project_template_t generated_project_templates[];
extern const size_t generated_project_templates_count;

size_t project_templates_count(void)
{
    return generated_project_templates_count;
}

const char *project_templates_name(size_t index)
{
    return index < generated_project_templates_count ? generated_project_templates[index].name : NULL;
}

bool project_templates_load(size_t index)
{
    if (index >= generated_project_templates_count) {
        ESP_LOGW(TAG, "template %u: no such template", (unsigned)index);
        return false;
    }
    const project_template_t *template = &generated_project_templates[index];
    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    if (!project_store_check_image(template->image, template->image_len, &payload, &payload_len, NULL)) {
        ESP_LOGW(TAG, "template '%s': invalid image - refused", template->name);
        return false;
    }
    return project_snapshot_load_buffer(payload, payload_len, template->name);
}

#endif
