#include "audio_backend.h"
#include <windows.h> // HANDLE, DWORD, etc.
#include <mmdeviceapi.h> // Required by IMMDevice...
#include <audioclient.h> // Require by IAudioClient...
#include <mmreg.h> // WAVEFORMATEXTENSIBLE...
#include <cstdio>
#include <cstring>
#include <vector>


// KSDATAFORMAT_SUBTYPE_PCM for format configuration.
static const GUID pcm_subtype = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// Pull mechanism event timeout.
static const DWORD wait_timeout_ms = 2000;


/**
 * Shared-mode, event-driven WASAPI: the default render device plays, the
 * default capture device records. Both go through the Windows audio engine,
 * which converts to and from our format (AUTOCONVERTPCM).
 * Rendering a stream: https://learn.microsoft.com/en-us/windows/win32/coreaudio/rendering-a-stream
 * Capturing a stream: https://learn.microsoft.com/en-us/windows/win32/coreaudio/capturing-a-stream
 */
class WindowsBackend : public AudioBackend {
  public:
    ~WindowsBackend() override;
    bool open(const engine_config &cfg, unsigned int threshold_frames) override;
    bool prime(unsigned int frames) override;
    bool start() override;
    Result write(const void *buffer, unsigned int frames) override;
    Result read(void *buffer, unsigned int frames) override;
  private:
    bool check(HRESULT hr, const char *side, const char *what);
    static WAVEFORMATEXTENSIBLE make_format(unsigned int rate, unsigned int channels, pcm_format format);
    bool open_client(EDataFlow flow, const WAVEFORMATEXTENSIBLE &format,
                      IMMDevice *&dev, IAudioClient *&cli, HANDLE &ev, const char *side);
    /**
     * First are the field for the device enumerator, device, client, render client, and a handle.
     * https://learn.microsoft.com/en-us/windows/win32/coreaudio/rendering-a-stream
     */
    // https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-immdeviceenumerator
    IMMDeviceEnumerator *enumerator = nullptr;
    // https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-immdevice
    IMMDevice *play_device = nullptr;
    IMMDevice *cap_device = nullptr;
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudioclient
    IAudioClient *play_client = nullptr;
    IAudioClient *cap_client = nullptr;
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudiorenderclient
    IAudioRenderClient *renderer = nullptr;
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudiocaptureclient
    IAudioCaptureClient *capturer = nullptr;
    // WINDOWS calls return an opaque handle object.
    HANDLE play_event = nullptr;
    HANDLE cap_event = nullptr;
    // In WASAPI, nothing blocks, so keep track of buffer frames available to write to.
    UINT32 play_buffer_frames = 0;
    UINT32 cap_buffer_frames = 0;
    // A capture packet must be released whole. The part of the last packet
    // that did not fit in this period waits here for the next read call.
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-releasebuffer
    std::vector<BYTE> carry;
    unsigned int carry_frames = 0;
    unsigned int carry_offset = 0;
    unsigned long discontinuities = 0;
    // TinyAlsa knows the format, and writes for us. WASAPI hands a device pointer, so have to set ourselves.
    unsigned int play_bytes_per_frame = 0;
    unsigned int cap_bytes_per_frame  = 0;
    bool com_ready = false;
    bool play_started = false;
    bool cap_started = false;
};

WindowsBackend::~WindowsBackend() {
  if (this->cap_started)
    this->cap_client->Stop();
  if (this->play_started)
    this->play_client->Stop();
  if (this->renderer)
    this->renderer->Release();
  if (this->capturer)
    this->capturer->Release();
  if (this->play_client)
    this->play_client->Release();
  if (this->cap_client)
    this->cap_client->Release();
  if (this->play_device)
    this->play_device->Release();
  if (this->cap_device)
    this->cap_device->Release();
  if (this->enumerator)
    this->enumerator->Release();
  if (this->play_event)
    CloseHandle(this->play_event);
  if (this->cap_event)
    CloseHandle(this->cap_event);
  if (this->discontinuities)
    fprintf(stderr, "NOTE: %lu capture discontinuities\n", this->discontinuities);
  // https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-couninitialize
  if (this->com_ready)
    CoUninitialize();
}

// https://learn.microsoft.com/en-us/windows/win32/com/error-handling-in-com
bool WindowsBackend::check(HRESULT hr, const char *side, const char *what) {
  if (SUCCEEDED(hr))
    return true;
  // https://learn.microsoft.com/en-us/office/client-developer/outlook/mapi/hresult
  fprintf(stderr, "FAIL: %s %s: HRESULT 0x%08lx\n", side, what,
          static_cast<unsigned long>(hr));
  return false;
}

WAVEFORMATEXTENSIBLE WindowsBackend::make_format(unsigned int rate, unsigned int channels, pcm_format format) {
  const unsigned int container_bits = pcm_format_to_bits(format);
  const unsigned int valid_bits = (format == PCM_FORMAT_S24_LE) ? 24 : container_bits;
  // Need to set an extensible wave format: https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible
  WAVEFORMATEXTENSIBLE f = {};
  f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  f.Format.nChannels = static_cast<WORD>(channels);
  f.Format.nSamplesPerSec = rate;
  f.Format.wBitsPerSample = static_cast<WORD>(container_bits);
  f.Format.nBlockAlign = static_cast<WORD>(channels * container_bits / 8);
  f.Format.nAvgBytesPerSec = rate * f.Format.nBlockAlign;
  f.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
  f.Samples.wValidBitsPerSample = static_cast<WORD>(valid_bits);
  f.SubFormat = pcm_subtype;
  // Set the channel mask: https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ksmedia/ns-ksmedia-ksaudio_channel_config
  if (channels == 1)
    f.dwChannelMask = SPEAKER_FRONT_CENTER;
  else if (channels == 2)
    f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
  return f;
}

// Default device for flow -> IAudioClient -> shared, event-driven, our
// format -> event handle. The same steps for render and capture.
bool WindowsBackend::open_client(EDataFlow flow, const WAVEFORMATEXTENSIBLE &format,
                      IMMDevice *&dev, IAudioClient *&cli, HANDLE &ev, const char *side) {
  // https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-immdeviceenumerator-getdefaultaudioendpoint
  if (!this->check(this->enumerator->GetDefaultAudioEndpoint(flow, eMultimedia, &dev),
                   side, "get default device"))
    return false;
  // https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-immdevice-activate
  if (!this->check(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                 reinterpret_cast<void **>(&cli)),
                   side, "activate audio client"))
    return false;
  // https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/ns-mmeapi-waveformatex
  WAVEFORMATEX *pwfx = nullptr;
  if (SUCCEEDED(cli->GetMixFormat(&pwfx))) {
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat
    printf("WASAPI %s mix: %lu samples per second, %u channels, and %u bits per sample.\n",
            side, pwfx->nSamplesPerSec, pwfx->nChannels, pwfx->wBitsPerSample);
    // Need to free wave format structure: https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-cotaskmemfree
    CoTaskMemFree(pwfx);
  }
  // Set auto conversion, event-driven, and quality enhancement flags:
  // https://learn.microsoft.com/en-us/windows/win32/coreaudio/audclnt-streamflags-xxx-constants
  DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  // Shared mode, event-driven: buffer duration and periodicity must be 0.
  // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-initialize
  if (!this->check(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0,
                                   &format.Format, nullptr),
                   side, "initialize shared stream"))
    return false;
  // Create an event: https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createeventw
  ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!ev) {
    fprintf(stderr, "FAIL: %s CreateEvent: %lu\n", side, GetLastError());
    return false;
  }
  // Set event handle: https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-seteventhandle
  return this->check(cli->SetEventHandle(ev), side, "set event handle");
}

// Called on the audio thread, from the engine's run.
bool WindowsBackend::open(const engine_config &cfg, unsigned int threshold_frames) {
  // WASAPI has no stop threshold: the engine's padding is what we fill.
  (void)threshold_frames;
  // https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-coinitializeex
  if (!this->check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "", "CoInitializeEx"))
    // https://learn.microsoft.com/en-us/windows/win32/api/objbase/ne-objbase-coinit
    return false;
  this->com_ready = true;
  // Where this pattern is from: https://learn.microsoft.com/en-us/windows/win32/coreaudio/rendering-a-stream
  // CoCreateInstance docs: // https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-cocreateinstance
  if (!this->check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                    CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void **>(&this->enumerator)),
                   "", "create device enumerator"))
    return false;

  // Render.
  const WAVEFORMATEXTENSIBLE play_format = make_format(cfg.rate, cfg.play_channels, cfg.play_format);
  this->play_bytes_per_frame = play_format.Format.nBlockAlign;
  if (!this->open_client(eRender, play_format, this->play_device, this->play_client,
                         this->play_event, "render"))
    return false;
  // Get the number of audio frames that the buffer can hold.
  // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getbuffersize
  if (!this->check(this->play_client->GetBufferSize(&this->play_buffer_frames), "render", "get buffer size"))
    return false;
  // Set the render service: https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getservice
  if (!this->check(this->play_client->GetService(__uuidof(IAudioRenderClient),
                                                 reinterpret_cast<void **>(&this->renderer)),
                   "render", "get render client"))
    return false;

  // Capture: the same steps, with the capture service instead of the render one.
  const WAVEFORMATEXTENSIBLE cap_format = make_format(cfg.rate, cfg.cap_channels, cfg.cap_format);
  this->cap_bytes_per_frame = cap_format.Format.nBlockAlign;
  if (!this->open_client(eCapture, cap_format, this->cap_device, this->cap_client,
                         this->cap_event, "capture"))
    return false;
  if (!this->check(this->cap_client->GetBufferSize(&this->cap_buffer_frames), "capture", "get buffer size"))
    return false;
  if (!this->check(this->cap_client->GetService(__uuidof(IAudioCaptureClient),
                                                reinterpret_cast<void **>(&this->capturer)),
                   "capture", "get capture client"))
    return false;

  // A packet is never bigger than the capture buffer, so neither is its
  // leftover. Allocated here, never on the way through read.
  this->carry.assign(static_cast<size_t>(this->cap_buffer_frames) * this->cap_bytes_per_frame, 0);
  return true;
}

bool WindowsBackend::prime(unsigned int frames) {
  // Stream only starts after calling start, so cannot wait with event. Fill what we can.
  const UINT32 n = frames < this->play_buffer_frames ? frames : this->play_buffer_frames;
  BYTE *data = nullptr;
  // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiorenderclient-getbuffer
  if (!this->check(this->renderer->GetBuffer(n, &data), "render", "priming GetBuffer"))
    return false;
  // Release the data gotten, so that stream can read. Mark the data as silent.
  // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiorenderclient-releasebuffer
  return this->check(this->renderer->ReleaseBuffer(n, AUDCLNT_BUFFERFLAGS_SILENT),
                     "render", "priming ReleaseBuffer");
}

bool WindowsBackend::start() {
  // Capture first, so the first read has data on its way.
  // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-start
  if (!this->check(this->cap_client->Start(), "capture", "start stream"))
    return false;
  this->cap_started = true;
  if (!this->check(this->play_client->Start(), "render", "start stream"))
    return false;
  this->play_started = true;
  return true;
}

Result WindowsBackend::write(const void *buffer, unsigned int frames) {
  const BYTE *src = static_cast<const BYTE *>(buffer);
  while (frames > 0) {
    UINT32 padding = 0;
    // Get the number of unread frames.
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getcurrentpadding
    if (!this->check(this->play_client->GetCurrentPadding(&padding), "render", "get padding"))
      return BACKEND_FAIL;
    const UINT32 room = this->play_buffer_frames - padding;
    if (room == 0) {
      // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitforsingleobject
      if (WaitForSingleObject(this->play_event, wait_timeout_ms) != WAIT_OBJECT_0) {
        fprintf(stderr, "FAIL: no render event from the audio engine in %lu ms\n", wait_timeout_ms);
        return BACKEND_FAIL;
      }
      continue;
    }
    const UINT32 num_frames_written = frames < room ? frames : room;
    BYTE *dst = nullptr;
    // Get the buffer, write to it, and then release it.
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudiorenderclient
    if (!this->check(this->renderer->GetBuffer(num_frames_written, &dst), "render", "GetBuffer"))
      return BACKEND_FAIL;
    memcpy(dst, src, static_cast<size_t>(num_frames_written) * this->play_bytes_per_frame);
    if (!this->check(this->renderer->ReleaseBuffer(num_frames_written, 0), "render", "ReleaseBuffer"))
      return BACKEND_FAIL;
    // Advance the source and frames left to write.
    src += static_cast<size_t>(num_frames_written) * this->play_bytes_per_frame;
    frames -= num_frames_written;
  }
  return BACKEND_OK;
}

// The mirror of write: until every frame is read, ask whether a packet is
// ready, wait on the event if none, else take what fits. The one difference:
// a capture packet is released whole, so what does not fit is carried over.
Result WindowsBackend::read(void *buffer, unsigned int frames) {
  BYTE *dst = static_cast<BYTE *>(buffer);

  // 1. What the last packet left over comes first: it is the oldest audio.
  if (this->carry_frames > 0) {
    const unsigned int n = frames < this->carry_frames ? frames : this->carry_frames;
    memcpy(dst, this->carry.data() + static_cast<size_t>(this->carry_offset) * this->cap_bytes_per_frame,
           static_cast<size_t>(n) * this->cap_bytes_per_frame);
    dst += static_cast<size_t>(n) * this->cap_bytes_per_frame;
    frames -= n;
    this->carry_offset += n;
    this->carry_frames -= n;
  }

  // 2. Then fresh packets until the period is full.
  while (frames > 0) {
    UINT32 packet = 0;
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getnextpacketsize
    if (!this->check(this->capturer->GetNextPacketSize(&packet), "capture", "get packet size"))
      return BACKEND_FAIL;
    if (packet == 0) {
      if (WaitForSingleObject(this->cap_event, wait_timeout_ms) != WAIT_OBJECT_0) {
        fprintf(stderr, "FAIL: no capture event from the audio engine in %lu ms\n", wait_timeout_ms);
        return BACKEND_FAIL;
      }
      continue;
    }

    BYTE *data = nullptr;
    UINT32 n = 0;
    DWORD flags = 0;
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer
    if (!this->check(this->capturer->GetBuffer(&data, &n, &flags, nullptr, nullptr),
                     "capture", "GetBuffer"))
      return BACKEND_FAIL;

    // SILENT: the data is meaningless, treat it as zeros. DISCONTINUITY:
    // a glitch upstream, counted, the stream goes on.
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/ne-audioclient-_audclnt_bufferflags
    const bool silent = flags & AUDCLNT_BUFFERFLAGS_SILENT;
    if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)
      this->discontinuities++;

    // What fits goes into the period.
    const UINT32 take = frames < n ? frames : n;
    const size_t take_bytes = static_cast<size_t>(take) * this->cap_bytes_per_frame;
    if (silent)
      memset(dst, 0, take_bytes);
    else
      memcpy(dst, data, take_bytes);

    // The rest waits in carry (empty here: step 1 used it up, or this is
    // the period's last packet).
    const UINT32 rest = n - take;
    if (rest > 0) {
      const size_t rest_bytes = static_cast<size_t>(rest) * this->cap_bytes_per_frame;
      if (silent)
        memset(this->carry.data(), 0, rest_bytes);
      else
        memcpy(this->carry.data(), data + take_bytes, rest_bytes);
      this->carry_offset = 0;
      this->carry_frames = rest;
    }

    // The whole packet, always: a partial release is not allowed.
    // https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-releasebuffer
    if (!this->check(this->capturer->ReleaseBuffer(n), "capture", "ReleaseBuffer"))
      return BACKEND_FAIL;

    dst += take_bytes;
    frames -= take;
  }
  return BACKEND_OK;
}

AudioBackend *create_backend() {
  return new WindowsBackend();
}
