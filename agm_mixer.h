#ifndef AGM_MIXER_H
#define AGM_MIXER_H

#include <agm/agm_api.h>
#include <tinyalsa/mixer.h>

#include <expat.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

constexpr uint32_t KEY_UNUSED = 0xFFFFFFFF;

class AgmMixer {
public:
    ~AgmMixer();

    bool open(const char *card_defs, const char *backend_conf,
              unsigned int card);

    bool setup_graph(unsigned int virtual_device, unsigned int physical_card,
                     unsigned int physical_device, bool capture,
                     const std::vector<agm_key_value> &graph_kvs,
                     unsigned int rate, unsigned int channels,
                     unsigned int bits);

    // A new gain for the gain module in the playback graph, while the graph
    // runs
    bool set_gain_param(uint16_t gain_q13);

private:
    struct Backend {
        std::string  name;
        unsigned int rate     = 0;
        unsigned int channels = 0;
        unsigned int bits     = 0;
        std::string  format_name;
        int          format   = 0;
    };

    struct Link {
        std::string frontend;
        std::string backend;
    };

    bool set_backend_config(const Link &link, Backend &backend);
    bool load_graph(const Link &link,
                    const std::vector<agm_key_value> &graph_kvs);
    bool connect(const Link &link);
    bool setup_mfc(const Link &link, const Backend &backend, bool capture,
                   unsigned int rate, unsigned int channels, unsigned int bits);

    static bool parse_xml(const char *xml_file, void *data,
                          XML_StartElementHandler start,
                          XML_EndElementHandler end,
                          XML_CharacterDataHandler text);

    std::string find_frontend(unsigned int virtual_device);
    static std::string find_backend(unsigned int physical_card,
                                    unsigned int physical_device, bool capture);
    bool read_backend_config(Backend &backend);

    bool find_module(const Link &link, uint32_t tag, uint32_t &instance_id);
    bool set_mfc_media_format(const Link &link, uint32_t instance_id,
                              unsigned int rate, unsigned int channels,
                              unsigned int bits);

    bool set_ctl(const std::string &name, const std::string &value);
    bool set_ctl(const std::string &name, const void *array, size_t count);
    bool get_ctl(const std::string &name, void *array, size_t count);

    mixer *virtual_mixer = nullptr;

    unsigned int virtual_card = 0;

    std::string card_defs_xml, backend_conf_xml;

    std::vector<Link> links;

    // The playback graph's link: the gain module is there
    Link play_link;
};

#endif
