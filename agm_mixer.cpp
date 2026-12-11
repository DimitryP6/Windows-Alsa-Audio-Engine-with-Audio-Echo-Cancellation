#include "agm_mixer.h"

#include <acdbdata/kvh2xml.h>
#include <sound/asound.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

constexpr uint32_t PARAM_ID_MFC_OUTPUT_MEDIA_FORMAT = 0x08001024;

constexpr uint16_t PCM_CHANNEL_L = 1;
constexpr uint16_t PCM_CHANNEL_R = 2;
constexpr uint16_t PCM_CHANNEL_C = 3;

struct BackendFormat {
    const char  *name;
    unsigned int bits;
    int          sndrv;
};

static const BackendFormat backend_formats[] = {
    { "PCM_FORMAT_S16_LE",  16, SNDRV_PCM_FORMAT_S16_LE  },
    { "PCM_FORMAT_S24_3LE", 24, SNDRV_PCM_FORMAT_S24_3LE },
    { "PCM_FORMAT_S24_LE",  24, SNDRV_PCM_FORMAT_S24_LE  },
    { "PCM_FORMAT_S32_LE",  32, SNDRV_PCM_FORMAT_S32_LE  },
};

AgmMixer::~AgmMixer()
{
    if (!virtual_mixer)
        return;

    for (const Link &link : links)
        set_ctl(link.frontend + " disconnect", link.backend);

    mixer_close(virtual_mixer);
}

bool AgmMixer::open(const char *card_defs, const char *backend_conf,
                    unsigned int card)
{
    virtual_mixer = mixer_open(card);
    if (!virtual_mixer) {
        fprintf(stderr, "FAIL: cannot open the mixer of virtual card %u\n",
                card);
        return false;
    }

    virtual_card     = card;
    card_defs_xml    = card_defs;
    backend_conf_xml = backend_conf;

    return true;
}

bool AgmMixer::setup_graph(unsigned int virtual_device,
                           unsigned int physical_card,
                           unsigned int physical_device, bool capture,
                           const std::vector<agm_key_value> &graph_kvs,
                           unsigned int rate, unsigned int channels,
                           unsigned int bits)
{
    if (!virtual_mixer)
        return false;

    Link link;
    link.frontend = find_frontend(virtual_device);
    link.backend  = find_backend(physical_card, physical_device, capture);
    if (link.frontend.empty() || link.backend.empty())
        return false;

    Backend backend;

    if (!set_backend_config(link, backend) || !load_graph(link, graph_kvs) ||
        !connect(link))
        return false;

    if (!capture)
        play_link = link;

    const char *label = capture ? "cap " : "play";

    printf("%s frontend: %s on card %u, device %u\n", label,
           link.frontend.c_str(), virtual_card, virtual_device);
    printf("%s backend : %s on card %u, device %u (%u Hz, %u ch, %u bits)\n",
           label, link.backend.c_str(), physical_card, physical_device,
           backend.rate, backend.channels, backend.bits);

    return setup_mfc(link, backend, capture, rate, channels, bits);
}

bool AgmMixer::set_backend_config(const Link &link, Backend &backend)
{
    backend.name = link.backend;
    if (!read_backend_config(backend))
        return false;

    const long media_config[4] = { backend.rate, backend.channels,
                                   backend.format,
                                   AGM_DATA_FORMAT_FIXED_POINT };

    return set_ctl(link.backend + " rate ch fmt", media_config, 4);
}

bool AgmMixer::load_graph(const Link &link,
                          const std::vector<agm_key_value> &graph_kvs)
{
    std::vector<uint32_t> metadata = { 0 };
    uint32_t num_kvs = 0;
    for (const agm_key_value &kv : graph_kvs) {
        if (kv.value == KEY_UNUSED)
            continue;

        metadata.push_back(kv.key);
        metadata.push_back(kv.value);
        num_kvs++;
    }
    metadata[0] = num_kvs;

    return set_ctl(link.frontend + " metadata", metadata.data(),
                   metadata.size() * sizeof(uint32_t));
}

bool AgmMixer::connect(const Link &link)
{
    if (!set_ctl(link.frontend + " connect", link.backend))
        return false;

    links.push_back(link);

    return true;
}

// The MFC converts between the stream and the backend: on playback it outputs
// the backend's config, on capture the stream's
bool AgmMixer::setup_mfc(const Link &link, const Backend &backend,
                         bool capture, unsigned int rate,
                         unsigned int channels, unsigned int bits)
{
    const uint32_t     tag = capture ? TAG_STREAM_MFC
                                     : PER_STREAM_PER_DEVICE_MFC;
    const unsigned int mfc_rate     = capture ? rate     : backend.rate;
    const unsigned int mfc_channels = capture ? channels : backend.channels;
    const unsigned int mfc_bits     = capture ? bits     : backend.bits;

    uint32_t instance_id = 0;

    if (!find_module(link, tag, instance_id)) {
        printf("%s MFC     : none\n", capture ? "cap " : "play");

        if (rate != backend.rate || channels != backend.channels ||
            bits != backend.bits)
            fprintf(stderr, "WARNING: no MFC in the %s graph, and the stream "
                            "(%u Hz, %u ch, %u bits) does not match the "
                            "backend\n", capture ? "capture" : "playback",
                    rate, channels, bits);

        return true;
    }

    if (!set_mfc_media_format(link, instance_id, mfc_rate, mfc_channels,
                              mfc_bits))
        return false;

    printf("%s MFC     : out %u Hz, %u ch, %u bits\n",
           capture ? "cap " : "play", mfc_rate, mfc_channels, mfc_bits);

    return true;
}

bool AgmMixer::parse_xml(const char *xml_file, void *data,
                         XML_StartElementHandler start,
                         XML_EndElementHandler end,
                         XML_CharacterDataHandler text)
{
    std::ifstream file(xml_file);
    if (!file) {
        fprintf(stderr, "FAIL: cannot open %s\n", xml_file);
        return false;
    }

    std::stringstream contents;
    contents << file.rdbuf();

    XML_Parser parser = XML_ParserCreate(nullptr);

    XML_SetUserData(parser, data);
    XML_SetElementHandler(parser, start, end);
    XML_SetCharacterDataHandler(parser, text);

    const std::string xml = contents.str();
    const bool parsed = XML_Parse(parser, xml.data(), xml.size(), XML_TRUE)
                        == XML_STATUS_OK;
    if (!parsed)
        fprintf(stderr, "FAIL: XML error in %s at line %lu\n", xml_file,
                XML_GetCurrentLineNumber(parser));

    XML_ParserFree(parser);

    return parsed;
}

std::string AgmMixer::find_frontend(unsigned int virtual_device)
{
    struct Search {
        unsigned int card;
        unsigned int device;
        std::string  text;
        unsigned int depth        = 0;
        bool         in_device    = false;
        bool         card_match   = false;
        bool         device_match = false;
        std::string  name;
    };

    Search search;
    search.card   = virtual_card;
    search.device = virtual_device;

    const bool parsed = parse_xml(card_defs_xml.c_str(), &search,
        [](void *data, const char *element, const char **) {
            Search *s = static_cast<Search *>(data);

            s->text.clear();
            s->depth++;

            if (strcmp(element, "pcm-device") == 0) {
                s->in_device    = true;
                s->device_match = false;
            }
        },
        [](void *data, const char *element) {
            Search *s = static_cast<Search *>(data);

            if (strcmp(element, "id") == 0) {
                const unsigned int id = strtoul(s->text.c_str(), nullptr, 10);

                if (s->depth == 3)
                    s->card_match = id == s->card;
                else if (s->in_device)
                    s->device_match = id == s->device;
            } else if (strcmp(element, "name") == 0 && s->in_device &&
                       s->card_match && s->device_match && s->name.empty()) {
                s->name = s->text;
            } else if (strcmp(element, "pcm-device") == 0) {
                s->in_device = false;
            }

            s->depth--;
        },
        [](void *data, const char *chars, int length) {
            static_cast<Search *>(data)->text.append(chars, length);
        });

    if (parsed && search.name.empty())
        fprintf(stderr, "FAIL: no frontend at virtual card %u, device %u in "
                        "%s\n", virtual_card, virtual_device,
                card_defs_xml.c_str());

    return search.name;
}

std::string AgmMixer::find_backend(unsigned int physical_card,
                                   unsigned int physical_device, bool capture)
{
    const std::string info = "/proc/asound/card" +
                             std::to_string(physical_card) + "/pcm" +
                             std::to_string(physical_device) +
                             (capture ? "c" : "p") + "/info";

    std::ifstream file(info);
    std::string   word;

    while (file >> word)
        if (word == "id:" && file >> word)
            return word;

    fprintf(stderr, "FAIL: no %s backend at physical card %u, device %u in "
                    "/proc/asound\n", capture ? "capture" : "playback",
            physical_card, physical_device);

    return "";
}

bool AgmMixer::read_backend_config(Backend &backend)
{
    const bool parsed = parse_xml(backend_conf_xml.c_str(), &backend,
        [](void *data, const char *element, const char **attrs) {
            Backend *b = static_cast<Backend *>(data);

            if (strcmp(element, "device") != 0)
                return;

            const char *name = nullptr;
            for (int i = 0; attrs[i]; i += 2)
                if (strcmp(attrs[i], "name") == 0)
                    name = attrs[i + 1];

            if (!name || b->name != name)
                return;

            for (int i = 0; attrs[i]; i += 2) {
                if (strcmp(attrs[i], "rate") == 0)
                    b->rate = atoi(attrs[i + 1]);
                else if (strcmp(attrs[i], "ch") == 0)
                    b->channels = atoi(attrs[i + 1]);
                else if (strcmp(attrs[i], "bits") == 0)
                    b->bits = atoi(attrs[i + 1]);
                else if (strcmp(attrs[i], "format") == 0)
                    b->format_name = attrs[i + 1];
            }
        },
        nullptr, nullptr);

    if (!parsed)
        return false;

    if (backend.rate == 0) {
        fprintf(stderr, "FAIL: backend %s is not in %s\n",
                backend.name.c_str(), backend_conf_xml.c_str());
        return false;
    }

    for (const BackendFormat &f : backend_formats) {
        const bool match = backend.format_name.empty()
                           ? f.bits == backend.bits
                           : backend.format_name == f.name;
        if (match) {
            backend.bits   = f.bits;
            backend.format = f.sndrv;
            return true;
        }
    }

    fprintf(stderr, "FAIL: backend %s has an unsupported format\n",
            backend.name.c_str());

    return false;
}

bool AgmMixer::find_module(const Link &link, uint32_t tag,
                           uint32_t &instance_id)
{
    if (!set_ctl(link.frontend + " control", link.backend))
        return false;

    uint32_t info[256] = {};

    if (!get_ctl(link.frontend + " getTaggedInfo", info, sizeof(info)))
        return false;

    unsigned int i = 1;

    for (uint32_t t = 0; t < info[0] && i + 3 < 256; t++) {
        const uint32_t tag_id      = info[i];
        const uint32_t num_modules = info[i + 1];

        if (tag_id == tag && num_modules > 0) {
            instance_id = info[i + 3];
            return true;
        }

        i += 2 + 2 * num_modules;
    }

    return false;
}

bool AgmMixer::set_mfc_media_format(const Link &link, uint32_t instance_id,
                                    unsigned int rate, unsigned int channels,
                                    unsigned int bits)
{
    if (channels < 1 || channels > 2) {
        fprintf(stderr, "FAIL: the MFC channel map covers 1 or 2 channels, "
                        "not %u\n", channels);
        return false;
    }

    struct {
        uint32_t module_instance_id;
        uint32_t param_id;
        uint32_t param_size;
        uint32_t error_code;
        int32_t  rate;
        int16_t  bits;
        int16_t  channels;
        uint16_t channel_map[2];
        uint32_t padding;
    } payload = {};

    payload.module_instance_id = instance_id;
    payload.param_id           = PARAM_ID_MFC_OUTPUT_MEDIA_FORMAT;
    payload.param_size         = 12;
    payload.rate               = rate;
    payload.bits               = bits;
    payload.channels           = channels;

    if (channels == 1) {
        payload.channel_map[0] = PCM_CHANNEL_C;
    } else {
        payload.channel_map[0] = PCM_CHANNEL_L;
        payload.channel_map[1] = PCM_CHANNEL_R;
    }

    return set_ctl(link.frontend + " control", link.backend) &&
           set_ctl(link.frontend + " setParam", &payload, sizeof(payload));
}

// The payload: the header every module parameter starts with
// (apm_module_param_data_t), then the parameter itself, field by field as
// param_id_module_gain_cfg_t in example_gain_module_api.h
bool AgmMixer::set_gain_param(uint16_t gain_q13)
{
    if (play_link.frontend.empty()) {
        fprintf(stderr, "FAIL: no playback graph to send the gain to\n");
        return false;
    }

    // EDIT 0: uncomment and complete the payload
    // HINT: you need to check QACT and example_gain_module_api.h

    struct GainConfig {
        uint16_t gain;
        uint16_t reserved;
    };

    struct {
        uint32_t   module_instance_id;
        uint32_t   param_id;
        uint32_t   param_size;
        uint32_t   error_code;
        GainConfig config;
    } payload = {};

    payload.module_instance_id = 0x4004;
    payload.param_id           = 0x8001175;
    payload.param_size         = sizeof(GainConfig);
    payload.config.gain        = gain_q13;
    payload.config.reserved    = 0x0;

    // EDIT 1: send the payload to the playback graph, with the usual
    // two controls (and remove 'return true')
    return set_ctl(play_link.frontend + " control", play_link.backend) &&
          set_ctl(play_link.frontend + " setParam", &payload, sizeof(payload));
}

bool AgmMixer::set_ctl(const std::string &name, const std::string &value)
{
    mixer_ctl *ctl = mixer_get_ctl_by_name(virtual_mixer, name.c_str());

    if (!ctl || mixer_ctl_set_enum_by_string(ctl, value.c_str()) != 0) {
        fprintf(stderr, "FAIL: cannot set %s to %s\n", name.c_str(),
                value.c_str());
        return false;
    }

    return true;
}

bool AgmMixer::set_ctl(const std::string &name, const void *array,
                       size_t count)
{
    mixer_ctl *ctl = mixer_get_ctl_by_name(virtual_mixer, name.c_str());

    if (!ctl || mixer_ctl_set_array(ctl, array, count) != 0) {
        fprintf(stderr, "FAIL: cannot set %s\n", name.c_str());
        return false;
    }

    return true;
}

bool AgmMixer::get_ctl(const std::string &name, void *array, size_t count)
{
    mixer_ctl *ctl = mixer_get_ctl_by_name(virtual_mixer, name.c_str());

    if (!ctl || mixer_ctl_get_array(ctl, array, count) != 0) {
        fprintf(stderr, "WARNING: cannot read %s\n", name.c_str());
        return false;
    }

    return true;
}
