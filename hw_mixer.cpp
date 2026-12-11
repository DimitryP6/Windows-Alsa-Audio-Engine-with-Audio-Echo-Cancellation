#include "hw_mixer.h"

#include <expat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

bool HwMixer::open(const char *xml_file, unsigned int card)
{
    std::ifstream file(xml_file);
    if (!file) {
        fprintf(stderr, "FAIL: cannot open %s\n", xml_file);
        return false;
    }

    std::stringstream text;
    text << file.rdbuf();

    XML_Parser parser = XML_ParserCreate(nullptr);

    XML_SetUserData(parser, this);
    XML_SetElementHandler(parser, start_element, end_element);

    const std::string xml = text.str();
    const bool parsed = XML_Parse(parser, xml.data(), xml.size(), XML_TRUE)
                        == XML_STATUS_OK;
    if (!parsed)
        fprintf(stderr, "FAIL: XML error in %s at line %lu\n", xml_file,
                XML_GetCurrentLineNumber(parser));

    XML_ParserFree(parser);

    if (!parsed)
        return false;

    card_mixer = mixer_open(card);
    if (!card_mixer) {
        fprintf(stderr, "FAIL: cannot open the mixer of card %u\n", card);
        return false;
    }

    for (const Item &ctl : defaults)
        set_ctl(ctl);

    return true;
}

HwMixer::~HwMixer()
{
    if (!card_mixer)
        return;

    for (const Item &ctl : defaults)
        set_ctl(ctl);

    mixer_close(card_mixer);
}

bool HwMixer::apply_path(const char *name)
{
    if (!card_mixer)
        return false;

    Path *path = find_path(name);
    if (!path) {
        fprintf(stderr, "FAIL: mixer path '%s' not found\n", name);
        return false;
    }

    if (path->applying) {
        fprintf(stderr, "WARNING: include cycle at mixer path '%s'; skipped\n",
                name);
        return false;
    }

    if (path->items.empty())
        fprintf(stderr, "WARNING: mixer path '%s' has no controls\n", name);

    path->applying = true;

    for (const Item &item : path->items) {
        if (item.is_include)
            apply_path(item.name.c_str());
        else
            set_ctl(item);
    }

    path->applying = false;

    return true;
}

void HwMixer::start_element(void *self, const char *element,
                            const char **attrs)
{
    HwMixer *mixer = static_cast<HwMixer *>(self);

    const char *name  = nullptr;
    const char *value = nullptr;

    for (int i = 0; attrs[i]; i += 2) {
        if (strcmp(attrs[i], "name") == 0)
            name = attrs[i + 1];
        else if (strcmp(attrs[i], "value") == 0)
            value = attrs[i + 1];
    }

    if (strcmp(element, "path") == 0) {
        mixer->depth++;

        if (mixer->depth == 1)
            mixer->paths.push_back({ name ? name : "", {} });
        else if (mixer->depth == 2 && name)
            mixer->paths.back().items.push_back({ name, "", true });
    } else if (strcmp(element, "ctl") == 0 && name && value) {
        if (mixer->depth == 0)
            mixer->defaults.push_back({ name, value, false });
        else
            mixer->paths.back().items.push_back({ name, value, false });
    }
}

void HwMixer::end_element(void *self, const char *element)
{
    if (strcmp(element, "path") == 0)
        static_cast<HwMixer *>(self)->depth--;
}

HwMixer::Path *HwMixer::find_path(const std::string &name)
{
    for (Path &path : paths)
        if (path.name == name)
            return &path;

    return nullptr;
}

void HwMixer::set_ctl(const Item &ctl)
{
    mixer_ctl *control = mixer_get_ctl_by_name(card_mixer, ctl.name.c_str());
    if (!control)
        return;

    if (mixer_ctl_get_type(control) == MIXER_CTL_TYPE_ENUM)
        mixer_ctl_set_enum_by_string(control, ctl.value.c_str());
    else
        mixer_ctl_set_value(control, 0, atoi(ctl.value.c_str()));
}
