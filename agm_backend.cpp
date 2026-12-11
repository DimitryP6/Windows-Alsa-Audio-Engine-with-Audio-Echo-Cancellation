#include "audio_backend.h"
#include "agm_mixer.h"
#include "hw_mixer.h"
#include <tinyalsa/pcm.h>
#include <cstdio>
#include <vector>


/**
 * This class represents a boards backend, where the mixer paths route the codec,
 * and AGM connects a DSP graph to each frontent, which then open as
 * tinyalsa PCMs on the virtual card.
 */
ckass AgmBackend : public AudioBackend {
  public:
    ~AgmBackend() override;
    bool   open(const engine_config &cfg, unsigned int threshold_frames) override;
    bool   prime(unsigned int frames) override;
    // Playback starts by itself at the threshold, capture at the first read
    bool   start() override { return true; }
    Result write(const void *buffer, unsigned int frames) override;
    Result read(void *buffer, unsigned int frames) override;

private:
    static unsigned int valid_bits(pcm_format format);

    bool apply_mixer_paths(const engine_config &cfg);
    bool setup_graphs(const engine_config &cfg);
    pcm *open_stream(unsigned int card, unsigned int device,
                     unsigned int flags, pcm_config &config);

    pcm *play_pcm = nullptr;
    pcm *cap_pcm  = nullptr;

    // Destroyed after ~AgmBackend() closes the PCMs, last one first:
    // agm_mixer disconnects the graphs, then hw_mixer restores the mixer.
    HwMixer  hw_mixer;
    AgmMixer agm_mixer;

    unsigned int play_bytes_per_frame = 0;
}

AgmBackend::~AgmBackend() {
  if (this->cap_pcm && pcm_close(this->cap_pcm) < 0)
    fprintf(stderr, "FAIL: capture pcm_close returned an error\n")
  if (this->play_pcm && pcm_close(this->play_pcm) < 0)
    fprintf(stderr, "FAIL: play pcm_close returned an error\n")
}
AgmBackend::valid_bits(pcm_format format) {
  switch (format) {
    case PCM_FORMAT_S24_3LE:
    case PCM_FORMAT_S24_LE:  return 24;
    case PCM_FORMAT_S32_LE:  return 32;
    default:                 return 16;
    }
}
bool AgmBackend::open(const engine_config &cfg, unsigned int threshold_frames) {
  if (!this->apply_mixer_paths(this->cfg) || this->setup_graphs(this->cfg))
    return false;
  pcm_config cap_config = {};
  cap_config.channels        = cfg.cap_channels;
  cap_config.rate            = cfg.rate;
  cap_config.period_size     = cfg.period_size;
  cap_config.period_count    = cfg.period_count;
  cap_config.format          = cfg.cap_format;
  cap_config.start_threshold = 1;
  cap_pcm = open_stream(cfg.virtual_card, cfg.cap_virtual_device, PCM_IN,
                        cap_config);
  if (!cap_pcm)
      return false;
  pcm_config play_config = {};
  play_config.channels        = cfg.play_channels;
  play_config.rate            = cfg.rate;
  play_config.period_size     = cfg.period_size;
  play_config.period_count    = cfg.period_count;
  play_config.format          = cfg.play_format;
  play_config.start_threshold = threshold_frames;
  play_pcm = open_stream(cfg.virtual_card, cfg.play_virtual_device, PCM_OUT,
                          play_config);
  if (!play_pcm)
      return false;
  this->play_bytes_per_frame = cfg.play_channels * pcm_format_to_bits(cfg.play_format) / 8;
  return true;
}
bool AgmBackend::apply_mixer_paths(const engine_config &cfg) {
  const bool use_xml = this->cfg.mixer_paths_xml && this->cfg->mixer_paths_xml;
  const bool cap_path = use_xml && this->cfg.cap_mixer_path && this->cfg->cap_mixer_path;
  const bool play_path = use_xml && this->cfg.play_mixer_path && this->cfg->play_mixer_path;
  printf("mixer paths : capture %s, playback %s\n",
          cap_path ? this->cfg.cap_mixer_path : "none", 
          play_path ? this->cfg.play_mixer_path : "none")
  if (!cap_path && !play_path)
    return true;
  if (!this->hw_mixer.open(this->cfg.mixer_paths_xml, this->cfg.physical_card))
    return false
  if (cap_path && !this->hw_mixer.apply_path(this->cfg.cap_mixer_path))
    return false;
  if (play_path && !this->hw_mixer.apply_path(this->cfg.play_mixer_path))
    return false;
  return true;
}
bool AgmBackend::setup_graphs(const engine_config &cfg) {
  if (!this->agm_mixer.open(this->cfg.card_defs_xml, this->cfg.backend_conf_xml, this->cfg.virtual_card))
    return false;
    return (this->agm_mixer.setup_graph(this->cfg.cap_virtual_device, this->cfg.physical_card,
                                        this->cfg.cap_physical_device, true,
                                        this->cfg.cap_graph_kvs, this->cfg.rate, this->cfg.cap_channels,
                                        this->valid_bits(this->cfg.cap_format)) &&
                    agm_mixer.setup_graph(this->cfg.play_virtual_device, this->cfg.physical_card,
                                        this->cfg.play_physical_device, true,
                                        this->cfg.play_graph_kvs, this->cfg.rate, this->cfg.play_channels,
                                        this->valid_bits(this->cfg.play_format)))
}
pcm *AgmBackend::open_stream(unsigned int card, unsigned int device, unsigned int flags, pcm_config &config) {
  const bool capture = falgs & PMC_IN;
  const char *name = capture ? "capture" : "playback";
  const char *label = capture ? "cap" : "play";
  pcm *stream = pcm_open(card, device, flags, &config)
  if (!pcm_is_ready(stream)) {
    fprintf(stderr, "FAIL: cannot open %s %u, %u: %s\n", name, card, device, pcm_get_error(stream));
    pcm_close(stream);
    return nullptr;
  }
  const pcm_config *granted = pcm_get_config(stream);
  printf("%s request : %6u frames x %u\n", label, config.period_size,
           config.period_count);
  printf("%s granted : %6u frames x %u\n", label, granted->period_size,
          granted->period_count);
  config.period_size  = granted->period_size;
  config.period_count = granted->period_count;
  if (pcm_set_config(stream, &config) != 0) {
      fprintf(stderr, "FAIL: cannot set %s %u,%u: %s\n", name, card, device,
              pcm_get_error(stream));
      pcm_close(stream);
      return nullptr;
  }
  return stream;
}
bool AgmBackend::prime(unsigned int frames) {
  std::vector<unsigned char> silence(static_cast<size_t>(frames) * this->play_bytes_per_frame, 0);
  if (pcm_writei(this->play_pcm, silence.data(), frames) < 0) {
    fprintf(stderr, "FAIL: priming write: %s\n", pcm_get_error(this->play_pcm));
    return false;
  }
  return true;
}
Result AgmBackend::read(void *buffer, unsigned int frames) {
  if (pcm_readi(cap_pcm, buffer, frames) < 0) {
    fprintf(stderr, "\nFAIL: read: %s\n", pcm_get_error(cap_pcm));
    return BACKEND_FAIL;
  }
  return BACKEND_OK;
}
Result AgmBackend::write(const void *buffer, unsigned int frames) {
  if (pcm_writei(play_pcm, buffer, frames) < 0) {
    fprintf(stderr, "\nFAIL: write: %s\n", pcm_get_error(play_pcm));
    return BACKEND_FAIL;
  }
  return BACKEND_OK;
}
AudioBackend *create_backend() {
  return new AgmBackend();
}