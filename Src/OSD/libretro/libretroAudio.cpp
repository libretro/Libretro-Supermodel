#include <OSD/Audio.h>
#include "Supermodel.h"
#include <cmath>
#include <algorithm>
#include <cstring>
#include <retro_spsc.h>
#include "libretro_cbs.h"
#include "LibretroTiming.h"

// Model 3 audio output is 44.1 kHz, mixed to stereo for Libretro.
#define SAMPLE_RATE_M3     (LibretroTiming::kAudioSampleRate)
#define MAX_SND_FREQ       (75)
#define MIN_SND_FREQ       (45)
#define MAX_LATENCY        (100)
#define NUM_CHANNELS_M3 (4)

Game::AudioTypes AudioType;
int nbHostAudioChannels = NUM_CHANNELS_M3;      // Number of channels on host

// Samples per video frame at the default 60 Hz; OpenAudio() recomputes it from SoundFreq.
#define SAMPLES_PER_FRAME_M3  (INT32)(SAMPLE_RATE_M3 * LibretroTiming::kMicroHzScale / \
                                      LibretroTiming::kDefaultFrameRateMicroHz)
#define BYTES_PER_SAMPLE_M3   (NUM_CHANNELS_M3 * sizeof(INT16))
#define BYTES_PER_FRAME_M3   (SAMPLES_PER_FRAME_M3 * BYTES_PER_SAMPLE_M3)


int samples_per_frame_host = SAMPLES_PER_FRAME_M3;
static int bytes_per_sample_host = BYTES_PER_SAMPLE_M3;
int bytes_per_frame_host = BYTES_PER_FRAME_M3;

// Balance percents for mixer
float BalanceLeftRight = 0;                     // 0 mid balance, 100: left only,  -100:right only 
float BalanceFrontRear = 0;                     // 0 mid balance, 100: front only, -100:right only 
// Mixer factor (depends on values above)
float balanceFactorFrontLeft  = 1.0f;
float balanceFactorFrontRight = 1.0f;
float balanceFactorRearLeft   = 1.0f;
float balanceFactorRearRight  = 1.0f;

static bool enabled = true;                     // True if sound output is enabled
// Stereo frames on their way from the sound board, which may run in a thread of
// its own, to the frontend. Neither side ever waits for the other.
static retro_spsc_t audioQueue;
static bool audioQueueReady = false;
static INT16 lastPlayedFrame[2] = { 0, 0 };     // Faded out if the sound board falls behind
static unsigned shortWrites = 0;                // Frontend batch callbacks that accepted fewer frames than requested
static AudioCallbackFPtr callback = NULL;       // Pointer to audio callback that is called when audio buffer is less than half empty
static void* callbackData = NULL;               // Pointer to data to be passed to audio callback when it is called
static const Util::Config::Node* s_config = 0;

// Called with the sound thread parked during a machine reset.
void ResetLibretroAudio()
{
    if (!audioQueueReady)
        return;

    // Start with two silent packets, so that the frontend has something to play
    // while the sound board produces its first ones.
    static const INT16 silence[2 * 1024] = {};
    size_t bytes = 2 * bytes_per_frame_host;
    retro_spsc_clear(&audioQueue);
    while (bytes > 0)
    {
        const size_t written = retro_spsc_write(&audioQueue, silence, std::min(bytes, sizeof(silence)));
        if (written == 0)
            break;
        bytes -= written;
    }
    lastPlayedFrame[0] = lastPlayedFrame[1] = 0;
}

void SetAudioCallback(AudioCallbackFPtr newCallback, void* newData)
{
    callback = newCallback;
    callbackData = newData;
}

void SetAudioEnabled(bool newEnabled)
{
    enabled = newEnabled;
}

/// <summary>
/// Set game audio mixing type
/// </summary>
/// <param name="type"></param>
void SetAudioType(Game::AudioTypes type)
{
    AudioType = type;
}

static INT16 MixINT16(float x, float y)
{
    INT32 sum = (INT32)((x + y)*0.5f); //!! dither
    if (sum > INT16_MAX) {
        sum = INT16_MAX;
    }
    if (sum < INT16_MIN) {
        sum = INT16_MIN;
    }
    return (INT16)sum;
}

static float MixFloat(float x, float y)
{
    return (x + y)*0.5f;
}

static INT16 ClampINT16(float x)
{
    INT32 xi = (INT32)x; //!! dither
    if (xi > INT16_MAX) {
        xi = INT16_MAX;
    }
    if (xi < INT16_MIN) {
        xi = INT16_MIN;
    }
    return (INT16)xi;
}
void PlayCallback(void* /*data*/, uint8_t* /*stream*/, int len)
{
    if (!enabled || !audio_batch_cb || !audioQueueReady) return;

    size_t frames = static_cast<size_t>(len) / bytes_per_sample_host;
    bool frontend_short_write = false;

    // The frontend reads right out of the queue. What it does not accept stays
    // queued for the next call, and nothing is submitted after it.
    while (frames > 0 && !frontend_short_write)
    {
        const void* data = nullptr;
        const size_t queued = retro_spsc_peek_span(&audioQueue, &data) / bytes_per_sample_host;
        const size_t requested = std::min(frames, queued);
        if (requested == 0)
            break;

        const INT16* samples = static_cast<const INT16*>(data);
        const size_t accepted = std::min(audio_batch_cb(samples, requested), requested);
        if (accepted > 0)
        {
            lastPlayedFrame[0] = samples[2 * (accepted - 1)];
            lastPlayedFrame[1] = samples[2 * (accepted - 1) + 1];
            retro_spsc_skip(&audioQueue, accepted * bytes_per_sample_host);
        }
        frames -= accepted;
        frontend_short_write = accepted != requested;
    }

    if (!frontend_short_write && frames > 0)
    {
        // The sound board has fallen behind. Fade to silence, which is less
        // jarring than a sudden stop.
        static INT16 fade_buf[2 * 2048];
        const size_t requested = std::min<size_t>(frames, 2048);
        for (size_t i = 0; i < requested; i++)
        {
            const float fade = 1.0f - (float)i / (float)requested;
            fade_buf[i*2]   = (INT16)(lastPlayedFrame[0] * fade);  // Left
            fade_buf[i*2+1] = (INT16)(lastPlayedFrame[1] * fade);  // Right
        }
        lastPlayedFrame[0] = lastPlayedFrame[1] = 0;
        frontend_short_write = audio_batch_cb(fade_buf, requested) < requested;
    }

    if (frontend_short_write)
        ++shortWrites;

    if (callback) callback(callbackData);
}

static void MixChannels(unsigned numSamples, const float* leftFrontBuffer, const float* rightFrontBuffer, const float* leftRearBuffer, const float* rightRearBuffer, void* dest, bool flipStereo)
{
    INT16* p = (INT16*)dest;

    if (nbHostAudioChannels == 1) {
        for (unsigned i = 0; i < numSamples; i++) {
            INT16 monovalue = MixINT16(
                MixFloat(leftFrontBuffer[i] * balanceFactorFrontLeft,rightFrontBuffer[i] * balanceFactorFrontRight),
                MixFloat(leftRearBuffer[i]  * balanceFactorRearLeft, rightRearBuffer[i]  * balanceFactorRearRight));
            *p++ = monovalue;
        }
    } else {
        // Flip again left/right if configured in audio
        switch (AudioType) {
        case Game::STEREO_RL:
        case Game::QUAD_1_FRL_2_RRL:
        case Game::QUAD_1_RRL_2_FRL:
            flipStereo = !flipStereo;
            break;
        default:
            break;
        }

        // Now order channels according to audio type
        if (nbHostAudioChannels == 2) {
            for (unsigned i = 0; i < numSamples; i++) {
                INT16 leftvalue = MixINT16(leftFrontBuffer[i] * balanceFactorFrontLeft, leftRearBuffer[i] * balanceFactorRearLeft);
                INT16 rightvalue = MixINT16(rightFrontBuffer[i]*balanceFactorFrontRight, rightRearBuffer[i]*balanceFactorRearRight);
                if (flipStereo) // swap left and right channels
                {
                    *p++ = rightvalue;
                    *p++ = leftvalue;
                } else {
                    *p++ = leftvalue;
                    *p++ = rightvalue;
                }
            }
        } else if (nbHostAudioChannels == 4) {
            for (unsigned i = 0; i < numSamples; i++) {
                float frontLeftValue = leftFrontBuffer[i]*balanceFactorFrontLeft;
                float frontRightValue = rightFrontBuffer[i]*balanceFactorFrontRight;
                float rearLeftValue = leftRearBuffer[i]*balanceFactorRearLeft;
                float rearRightValue = rightRearBuffer[i]*balanceFactorRearRight;

                // Check game audio type
                switch (AudioType) {
                case Game::MONO: {
                    INT16 monovalue = MixINT16(MixFloat(frontLeftValue, frontRightValue), MixFloat(rearLeftValue, rearRightValue));
                    *p++ = monovalue;
                    *p++ = monovalue;
                    *p++ = monovalue;
                    *p++ = monovalue;
                } break;

                case Game::STEREO_LR:
                case Game::STEREO_RL: {
                    INT16 leftvalue =  MixINT16(frontLeftValue, frontRightValue);
                    INT16 rightvalue = MixINT16(rearLeftValue,  rearRightValue);
                    if (flipStereo) // swap left and right channels
                    {
                        *p++ = rightvalue;
                        *p++ = leftvalue;
                        *p++ = rightvalue;
                        *p++ = leftvalue;
                    } else {
                        *p++ = leftvalue;
                        *p++ = rightvalue;
                        *p++ = leftvalue;
                        *p++ = rightvalue;
                    }
                } break;

                case Game::QUAD_1_FLR_2_RLR:
                case Game::QUAD_1_FRL_2_RRL: {
                    // Normal channels Front Left/Right then Rear Left/Right
                    if (flipStereo) // swap left and right channels
                    {
                        *p++ = ClampINT16(frontRightValue);
                        *p++ = ClampINT16(frontLeftValue);
                        *p++ = ClampINT16(rearRightValue);
                        *p++ = ClampINT16(rearLeftValue);
                    } else {
                        *p++ = ClampINT16(frontLeftValue);
                        *p++ = ClampINT16(frontRightValue);
                        *p++ = ClampINT16(rearLeftValue);
                        *p++ = ClampINT16(rearRightValue);
                    }
                } break;

                case Game::QUAD_1_RLR_2_FLR:
                case Game::QUAD_1_RRL_2_FRL:
                    // Reversed channels Front/Rear Left then Front/Rear Right
                    if (flipStereo) // swap left and right channels
                    {
                        *p++ = ClampINT16(rearRightValue);
                        *p++ = ClampINT16(rearLeftValue);
                        *p++ = ClampINT16(frontRightValue);
                        *p++ = ClampINT16(frontLeftValue);
                    } else {
                        *p++ = ClampINT16(rearLeftValue);
                        *p++ = ClampINT16(rearRightValue);
                        *p++ = ClampINT16(frontLeftValue);
                        *p++ = ClampINT16(frontRightValue);
                    }
                    break;

                case Game::QUAD_1_LR_2_FR_MIX:
                    // Split mix: one goes to left/right, other front/rear (mono)
                    // =>Remix all!
                    INT16 newfrontLeftValue = MixINT16(frontLeftValue, rearLeftValue);
                    INT16 newfrontRightValue = MixINT16(frontLeftValue, rearRightValue);
                    INT16 newrearLeftValue = MixINT16(frontRightValue, rearLeftValue);
                    INT16 newrearRightValue = MixINT16(frontRightValue, rearRightValue);

                    if (flipStereo) // swap left and right channels
                    {
                        *p++ = newfrontRightValue;
                        *p++ = newfrontLeftValue;
                        *p++ = newrearRightValue;
                        *p++ = newrearLeftValue;
                    } else {
                        *p++ = newfrontLeftValue;
                        *p++ = newfrontRightValue;
                        *p++ = newrearLeftValue;
                        *p++ = newrearRightValue;
                    }
                    break;
                }
            }
        }
    }
}

/// <summary>
/// Prepare audio subsystem on host.
/// </summary>
/// <param name="config"></param>
/// <returns></returns>
Result OpenAudio(const Util::Config::Node& config)
{
    s_config = &config;

    // 1. Channel Configuration
    // We force this to 2 (Stereo) for Libretro unless you specifically 
    // want to support 4-channel surround in RetroArch (which is complex).
    nbHostAudioChannels = 2; 

    // Mixer Balance Logic
    float balancelr = std::max(-100.f, std::min(100.f, s_config->Get("BalanceLeftRight").ValueAs<float>()));
    balancelr *= 0.01f;
    BalanceLeftRight = balancelr;

    float balancefr = std::max(-100.f, std::min(100.f, s_config->Get("BalanceFrontRear").ValueAs<float>()));
    balancefr *= 0.01f;
    BalanceFrontRear = balancefr;

    balanceFactorFrontLeft  = (BalanceLeftRight < 0.f ? 1.f + BalanceLeftRight : 1.f) * (BalanceFrontRear < 0 ? 1.f + BalanceFrontRear : 1.f);
    balanceFactorFrontRight = (BalanceLeftRight > 0.f ? 1.f - BalanceLeftRight : 1.f) * (BalanceFrontRear < 0 ? 1.f + BalanceFrontRear : 1.f);
    balanceFactorRearLeft   = (BalanceLeftRight < 0.f ? 1.f + BalanceLeftRight : 1.f) * (BalanceFrontRear > 0 ? 1.f - BalanceFrontRear : 1.f);
    balanceFactorRearRight  = (BalanceLeftRight > 0.f ? 1.f - BalanceLeftRight : 1.f) * (BalanceFrontRear > 0 ? 1.f - BalanceFrontRear : 1.f);

    // 2. Timing Calculations
    // Model 3 internal rate is 44100Hz.
    float soundFreq_Hz = (float)s_config->Get("SoundFreq").ValueAs<float>();
    if (soundFreq_Hz > MAX_SND_FREQ) soundFreq_Hz = MAX_SND_FREQ;
    if (soundFreq_Hz < MIN_SND_FREQ) soundFreq_Hz = MIN_SND_FREQ;

    samples_per_frame_host = (INT32)(SAMPLE_RATE_M3 / soundFreq_Hz);
    bytes_per_sample_host = (nbHostAudioChannels * sizeof(INT16));
    bytes_per_frame_host = (samples_per_frame_host * bytes_per_sample_host);

    // 3. Queue between the sound board and the frontend
    if (audioQueueReady)
        retro_spsc_free(&audioQueue);
    audioQueueReady = retro_spsc_init(&audioQueue, 8192 * bytes_per_sample_host);
    if (!audioQueueReady)
        return Result::FAIL;
    ResetLibretroAudio();
    shortWrites = 0;

    // In Libretro, "starting" audio just means we are ready to accept calls.
    enabled = true; 

    return Result::OKAY;
}

bool OutputAudio(unsigned numSamples, const float* leftFrontBuffer, const float* rightFrontBuffer, const float* leftRearBuffer, const float* rightRearBuffer, bool flipStereo)
{
    if (!audioQueueReady)
        return true;

    if (numSamples > (unsigned)samples_per_frame_host)
        numSamples = samples_per_frame_host;

    // Without room for all of it the packet is dropped
    const size_t room = retro_spsc_write_avail(&audioQueue);
    if (room < numSamples * bytes_per_sample_host)
        return true;

    // Mix straight into the queue, in two parts if it wraps around
    for (unsigned done = 0; done < numSamples; )
    {
        void* dest = nullptr;
        const size_t span = retro_spsc_write_begin(&audioQueue, &dest) / bytes_per_sample_host;
        const unsigned count = (unsigned)std::min<size_t>(numSamples - done, span);
        if (count == 0)
            break;
        MixChannels(count, leftFrontBuffer + done, rightFrontBuffer + done,
                    leftRearBuffer + done, rightRearBuffer + done, dest, flipStereo);
        retro_spsc_write_end(&audioQueue, count * bytes_per_sample_host);
        done += count;
    }

    // Three packets are enough: one for the frame at hand, one for the next, and
    // one in case the sound board's thread is late. More would only add latency.
    const size_t queued = audioQueue.capacity - room + numSamples * bytes_per_sample_host;
    return queued >= 3 * (size_t)bytes_per_frame_host;
}


void CloseAudio()
{
    if (audioQueueReady)
        retro_spsc_free(&audioQueue);
    audioQueueReady = false;

    if (shortWrites > 0)
        InfoLog("[Supermodel] Audio frontend reported %u partial batch submission(s); unaccepted frames were kept for the next one.",
                shortWrites);
}
