#ifndef AUDIO_OUTPUT_H
#define AUDIO_OUTPUT_H

#include <alsa/asoundlib.h>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

class AudioOutput {
public:
    AudioOutput();
    ~AudioOutput();

    bool init(const char* device_name = "default",
              uint32_t sample_rate = 48000,
              int channels = 1,
              bool nonblocking = false);
    void close(bool drain = true);

    bool isOpen() const { return pcm_handle != nullptr; }

    // Reopen the output with the parameters of the last init() if it is not
    // open. An open can fail for a few seconds while another program holds the
    // codec (PipeWire keeps it for about 5 s after the last sound), so playback
    // loops call this instead of isOpen(). Attempts are at least a second
    // apart, ten seconds once the output has been missing for a while.
    // Call it from the thread that writes. Returns true when the output is open.
    bool ensureOpen();

    // Write interleaved audio samples to the playback buffer.
    bool write(const std::vector<int16_t>& samples);

    // Available frames in ALSA buffer (to avoid overflow)
    snd_pcm_sframes_t getAvailableFrames();

    // Suppress underrun/suspend messages (used by short UI beeps, where an
    // underrun between beeps is expected and harmless).
    void setQuiet(bool quiet) { quiet_ = quiet; }

private:
    snd_pcm_t* pcm_handle;
    uint32_t sample_rate;
    int channels;
    snd_pcm_uframes_t period_size;
    snd_pcm_uframes_t buffer_size;
    bool quiet_ = false;
    bool nonblocking_ = false;
    std::string device_ = "default";
    uint32_t requested_rate_ = 48000;
    int failed_opens_ = 0;
    std::chrono::steady_clock::time_point last_attempt_{};

    bool open();
    bool recover(int err);
};

#endif // AUDIO_OUTPUT_H
