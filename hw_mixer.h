#ifndef HW_MIXER_H
#define HW_MIXER_H

#include <tinyalsa/mixer.h>

#include <string>
#include <vector>

class HwMixer {
public:
    ~HwMixer();

    bool open(const char *xml_file, unsigned int card);

    bool apply_path(const char *name);

private:
    struct Item {
        std::string name;
        std::string value;
        bool        is_include;
    };

    struct Path {
        std::string       name;
        std::vector<Item> items;
        bool              applying = false;
    };

    static void start_element(void *self, const char *element,
                              const char **attrs);
    static void end_element(void *self, const char *element);

    Path *find_path(const std::string &name);
    void  set_ctl(const Item &ctl);

    mixer *card_mixer = nullptr;

    std::vector<Item> defaults;
    std::vector<Path> paths;

    int depth = 0;
};

#endif
