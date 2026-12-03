/* Copyright (C) 2026 Retrom Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#ifdef __EMSCRIPTEN__

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <emscripten/wasm_worker.h>
#include <emscripten/webaudio.h>

#include "sdl_compat.h"
#include "config.h"
#include "dri.h"
#include "fileio.h"
#include "game_id.h"
#include "mako.h"
#include "music_decoder.h"
#include "fm/mako_ymfm.h"
#include "retrom_host.h"

namespace {

static emscripten_lock_t g_mixer_lock = EMSCRIPTEN_LOCK_T_STATIC_INITIALIZER;
static int g_sample_rate = 44100;
static bool g_audio_started = false;
alignas(16) static uint8_t g_aw_stack[64 * 1024];

void lock_mixer()
{
	emscripten_lock_waitinf_acquire(&g_mixer_lock);
}

void unlock_mixer()
{
	emscripten_lock_release(&g_mixer_lock);
}

inline float clamp_sample(float v)
{
	if (v > 1.0f) return 1.0f;
	if (v < -1.0f) return -1.0f;
	return v;
}

/* Decode arbitrary SDL_AudioSpec PCM frames into interleaved stereo float. */
void convert_to_stereo_float(const Uint8* src, int frames, const SDL_AudioSpec& spec, float* dst)
{
	const int ch = spec.channels;
	for (int i = 0; i < frames; ++i) {
		float l = 0.0f;
		float r = 0.0f;
		switch (spec.format) {
		case AUDIO_S16SYS: {
			const int16_t* s = reinterpret_cast<const int16_t*>(src) + i * ch;
			l = static_cast<float>(s[0]) * (1.0f / 32768.0f);
			r = ch >= 2 ? static_cast<float>(s[1]) * (1.0f / 32768.0f) : l;
			break;
		}
		case AUDIO_U8: {
			const uint8_t* s = src + i * ch;
			l = (static_cast<float>(s[0]) - 128.0f) * (1.0f / 128.0f);
			r = ch >= 2 ? (static_cast<float>(s[1]) - 128.0f) * (1.0f / 128.0f) : l;
			break;
		}
		case AUDIO_S8: {
			const int8_t* s = reinterpret_cast<const int8_t*>(src) + i * ch;
			l = static_cast<float>(s[0]) * (1.0f / 128.0f);
			r = ch >= 2 ? static_cast<float>(s[1]) * (1.0f / 128.0f) : l;
			break;
		}
		case AUDIO_S32SYS: {
			const int32_t* s = reinterpret_cast<const int32_t*>(src) + i * ch;
			l = static_cast<float>(static_cast<double>(s[0]) / 2147483648.0);
			r = ch >= 2 ? static_cast<float>(static_cast<double>(s[1]) / 2147483648.0) : l;
			break;
		}
		case AUDIO_F32SYS: {
			const float* s = reinterpret_cast<const float*>(src) + i * ch;
			l = s[0];
			r = ch >= 2 ? s[1] : l;
			break;
		}
		default:
			break;
		}
		dst[i * 2] = l;
		dst[i * 2 + 1] = r;
	}
}

/* Memory-backed BGM stream (MP3 / OGG / WAV) with zero-alloc AudioWorklet resampling. */
class MusicStream {
public:
	MusicStream(std::unique_ptr<MusicDecoder> decoder, int loops, int dst_rate)
		: decoder_(std::move(decoder)),
		  loops_(loops),
		  dst_rate_(dst_rate > 0 ? dst_rate : 44100)
	{
		if (!decoder_ || !decoder_->is_open())
			return;
		spec_ = decoder_->spec();
		if (spec_.freq <= 0 || spec_.channels < 1 || spec_.channels > 2)
			return;
		step_ = static_cast<double>(spec_.freq) / static_cast<double>(dst_rate_);
		playing_.store(true, std::memory_order_release);
	}

	bool is_open() const { return playing_.load(std::memory_order_acquire); }
	bool is_playing() const { return playing_.load(std::memory_order_acquire); }

	/* Called ONLY from AudioWorklet under g_mixer_lock; zero WASMFS / Atomics.wait / heap alloc. */
	void mix(float* mix_l, float* mix_r, int out_frames)
	{
		if (!playing_.load(std::memory_order_relaxed))
			return;

		for (int i = 0; i < out_frames; ++i) {
			while (buf_pos_ + 1.0 >= static_cast<double>(buf_frames_)) {
				if (!refill()) {
					if (buf_pos_ < static_cast<double>(buf_frames_)) {
						int idx = static_cast<int>(buf_pos_);
						mix_l[i] += buf_[idx * 2];
						mix_r[i] += buf_[idx * 2 + 1];
						buf_pos_ += step_;
					} else {
						playing_.store(false, std::memory_order_release);
						return;
					}
					break;
				}
			}
			if (buf_pos_ >= static_cast<double>(buf_frames_)) {
				playing_.store(false, std::memory_order_release);
				return;
			}
			int idx0 = static_cast<int>(buf_pos_);
			int idx1 = (idx0 + 1 < buf_frames_) ? (idx0 + 1) : idx0;
			float frac = static_cast<float>(buf_pos_ - static_cast<double>(idx0));
			float l = buf_[idx0 * 2] + (buf_[idx1 * 2] - buf_[idx0 * 2]) * frac;
			float r = buf_[idx0 * 2 + 1] + (buf_[idx1 * 2 + 1] - buf_[idx0 * 2 + 1]) * frac;
			mix_l[i] += l;
			mix_r[i] += r;
			buf_pos_ += step_;
		}
	}

private:
	static constexpr int kDecodeChunk = 512;
	static constexpr int kBufCap = kDecodeChunk + 4;

	bool refill()
	{
		if (eof_)
			return false;

		int keep = 0;
		int consumed = static_cast<int>(buf_pos_);
		if (consumed < buf_frames_) {
			keep = buf_frames_ - consumed;
			if (keep > 4) keep = 4;
			std::memmove(buf_.data(), buf_.data() + consumed * 2, keep * 2 * sizeof(float));
			buf_pos_ -= static_cast<double>(consumed);
		} else {
			buf_pos_ = 0.0;
		}
		buf_frames_ = keep;

		int space = kBufCap - buf_frames_;
		int want = std::min(kDecodeChunk, space);
		if (want <= 0)
			return true;

		DecodedChunk chunk = decoder_->decode(want);
		if (chunk.frames <= 0) {
			if (loops_ > 0 && --loops_ == 0) {
				eof_ = true;
				return false;
			}
			decoder_->seek_start();
			chunk = decoder_->decode(want);
			if (chunk.frames <= 0) {
				eof_ = true;
				return false;
			}
		}

		convert_to_stereo_float(chunk.data, chunk.frames, spec_, buf_.data() + buf_frames_ * 2);
		buf_frames_ += chunk.frames;
		return true;
	}

	std::unique_ptr<MusicDecoder> decoder_;
	SDL_AudioSpec spec_{};
	int loops_ = 0;
	int dst_rate_ = 44100;
	double step_ = 1.0;
	double buf_pos_ = 0.0;
	int buf_frames_ = 0;
	bool eof_ = false;
	std::atomic<bool> playing_{false};
	std::array<float, kBufCap * 2> buf_{};
};

/* FM stream wrapping MakoYmfm; resamples cleanly if host AudioContext exceeds 48 kHz. */
class FmStream {
public:
	FmStream(int dst_rate, std::vector<uint8_t> data)
		: dst_rate_(dst_rate > 0 ? dst_rate : 44100),
		  fm_rate_(dst_rate_ <= 48000 ? dst_rate_ : 44100),
		  fm_(fm_rate_, std::move(data)),
		  step_(static_cast<double>(fm_rate_) / static_cast<double>(dst_rate_))
	{}

	void mix(float* mix_l, float* mix_r, int out_frames)
	{
		if (fm_rate_ == dst_rate_) {
			int16_t tmp[128 * 2];
			int offset = 0;
			while (offset < out_frames) {
				int chunk = std::min(128, out_frames - offset);
				fm_.Process(tmp, chunk);
				for (int i = 0; i < chunk; ++i) {
					mix_l[offset + i] += static_cast<float>(tmp[i * 2]) * (1.0f / 32768.0f);
					mix_r[offset + i] += static_cast<float>(tmp[i * 2 + 1]) * (1.0f / 32768.0f);
				}
				offset += chunk;
			}
			return;
		}

		for (int i = 0; i < out_frames; ++i) {
			while (buf_pos_ + 1.0 >= static_cast<double>(buf_frames_)) {
				refill();
			}
			int idx0 = static_cast<int>(buf_pos_);
			int idx1 = (idx0 + 1 < buf_frames_) ? (idx0 + 1) : idx0;
			float frac = static_cast<float>(buf_pos_ - static_cast<double>(idx0));
			mix_l[i] += buf_[idx0 * 2] + (buf_[idx1 * 2] - buf_[idx0 * 2]) * frac;
			mix_r[i] += buf_[idx0 * 2 + 1] + (buf_[idx1 * 2 + 1] - buf_[idx0 * 2 + 1]) * frac;
			buf_pos_ += step_;
		}
	}

	void get_mark(int* mark, int* loop)
	{
		fm_.get_mark(mark, loop);
	}

private:
	static constexpr int kChunk = 128;
	static constexpr int kCap = kChunk + 4;

	void refill()
	{
		int keep = 0;
		int consumed = static_cast<int>(buf_pos_);
		if (consumed < buf_frames_) {
			keep = buf_frames_ - consumed;
			if (keep > 4) keep = 4;
			std::memmove(buf_.data(), buf_.data() + consumed * 2, keep * 2 * sizeof(float));
			buf_pos_ -= static_cast<double>(consumed);
		} else {
			buf_pos_ = 0.0;
		}
		buf_frames_ = keep;

		int16_t tmp[kChunk * 2];
		fm_.Process(tmp, kChunk);
		for (int i = 0; i < kChunk; ++i) {
			buf_[(buf_frames_ + i) * 2] = static_cast<float>(tmp[i * 2]) * (1.0f / 32768.0f);
			buf_[(buf_frames_ + i) * 2 + 1] = static_cast<float>(tmp[i * 2 + 1]) * (1.0f / 32768.0f);
		}
		buf_frames_ += kChunk;
	}

	int dst_rate_;
	int fm_rate_;
	MakoYmfm fm_;
	double step_;
	double buf_pos_ = 0.0;
	int buf_frames_ = 0;
	std::array<float, kCap * 2> buf_{};
};

/* Pre-converted stereo float PCM sound effect stream (zero-alloc in AudioWorklet). */
struct PcmStream {
	std::vector<float> samples; /* interleaved stereo at g_sample_rate */
	size_t frame_pos = 0;
	int loops_remaining = 0;    /* -1 for infinite */
	bool playing = false;

	void mix(float* mix_l, float* mix_r, int out_frames)
	{
		if (!playing || samples.size() < 2) {
			playing = false;
			return;
		}
		const size_t total_frames = samples.size() / 2;
		for (int i = 0; i < out_frames; ++i) {
			if (frame_pos >= total_frames) {
				if (loops_remaining > 0) {
					loops_remaining--;
				}
				if (loops_remaining == 0) {
					playing = false;
					return;
				}
				frame_pos = 0;
			}
			mix_l[i] += samples[frame_pos * 2];
			mix_r[i] += samples[frame_pos * 2 + 1];
			frame_pos++;
		}
	}
};

static std::unique_ptr<MusicStream> g_music;
static std::unique_ptr<FmStream> g_fm;
static std::unique_ptr<PcmStream> g_pcm;

bool audio_callback(int num_inputs, const AudioSampleFrame* inputs,
                    int num_outputs, AudioSampleFrame* outputs,
                    int num_params, const AudioParamFrame* params,
                    void* user_data)
{
	(void)num_inputs;
	(void)inputs;
	(void)num_params;
	(void)params;
	(void)user_data;

	if (num_outputs < 1)
		return false;

	const int frames = outputs[0].samplesPerChannel;
	const int channels = outputs[0].numberOfChannels;
	if (frames <= 0 || channels <= 0)
		return true;

	if (retrom_is_shutting_down()) {
		std::memset(outputs[0].data, 0, static_cast<size_t>(frames * channels) * sizeof(float));
		return false;
	}
	if (retrom_is_paused()) {
		std::memset(outputs[0].data, 0, static_cast<size_t>(frames * channels) * sizeof(float));
		return true;
	}

	float mix_l[128];
	float mix_r[128];

	/* AudioWorklet cannot call Atomics.wait; use busyspin lock. */
	emscripten_lock_busyspin_waitinf_acquire(&g_mixer_lock);
	int processed = 0;
	while (processed < frames) {
		int chunk = std::min(128, frames - processed);
		std::memset(mix_l, 0, static_cast<size_t>(chunk) * sizeof(float));
		std::memset(mix_r, 0, static_cast<size_t>(chunk) * sizeof(float));

		if (g_fm)
			g_fm->mix(mix_l, mix_r, chunk);
		if (g_music)
			g_music->mix(mix_l, mix_r, chunk);
		if (g_pcm)
			g_pcm->mix(mix_l, mix_r, chunk);

		for (int i = 0; i < chunk; ++i) {
			outputs[0].data[processed + i] = clamp_sample(mix_l[i]);
			if (channels >= 2) {
				outputs[0].data[frames + processed + i] = clamp_sample(mix_r[i]);
			}
		}
		processed += chunk;
	}
	emscripten_lock_release(&g_mixer_lock);

	return true;
}

void aw_processor_created(EMSCRIPTEN_WEBAUDIO_T audio_context, bool success, void* user_data)
{
	(void)user_data;
	if (!success) {
		WARNING("emscripten_create_wasm_audio_worklet_processor_async failed");
		return;
	}
	int output_channel_counts[1] = { 2 };
	EmscriptenAudioWorkletNodeCreateOptions options = {};
	options.numberOfInputs = 0;
	options.numberOfOutputs = 1;
	options.outputChannelCounts = output_channel_counts;

	EMSCRIPTEN_WEBAUDIO_T node = emscripten_create_wasm_audio_worklet_node(
		audio_context, "system3_mixer", &options, &audio_callback, nullptr);
	EM_ASM({
		const audioWorkletNode = emscriptenGetAudioObject($0);
		if (Module.shell && Module.shell.get_audio_dest_node) {
			const dest = Module.shell.get_audio_dest_node();
			if (dest) audioWorkletNode.connect(dest);
		}
	}, node);
}

void aw_initialized(EMSCRIPTEN_WEBAUDIO_T audio_context, bool success, void* user_data)
{
	(void)user_data;
	if (!success) {
		WARNING("emscripten_start_wasm_audio_worklet_thread_async failed");
		return;
	}
	WebAudioWorkletProcessorCreateOptions opts = {};
	opts.name = "system3_mixer";
	emscripten_create_wasm_audio_worklet_processor_async(
		audio_context, &opts, &aw_processor_created, nullptr);
}

void audio_device_start_mainthread(void*)
{
	EMSCRIPTEN_WEBAUDIO_T context = EM_ASM_INT({
		if (!Module.shell || !Module.shell.get_audio_dest_node)
			return 0;
		const dest = Module.shell.get_audio_dest_node();
		if (!dest || !dest.context)
			return 0;
		return emscriptenRegisterAudioObject(dest.context);
	});
	if (context) {
		emscripten_start_wasm_audio_worklet_thread_async(
			context, g_aw_stack, sizeof(g_aw_stack), &aw_initialized, nullptr);
	}
}

void ensure_audio_worklet_started()
{
	int rate = MAIN_THREAD_EM_ASM_INT({
		if (Module.shell && Module.shell.get_audio_dest_node) {
			const dest = Module.shell.get_audio_dest_node();
			if (dest && dest.context && dest.context.sampleRate) {
				return dest.context.sampleRate | 0;
			}
		}
		return 44100;
	});
	if (rate > 0)
		g_sample_rate = rate;

	if (!g_audio_started) {
		g_audio_started = true;
		em_proxying_queue* q = emscripten_proxy_get_system_queue();
		emscripten_proxy_async(q, emscripten_main_runtime_thread_id(), &audio_device_start_mainthread, nullptr);
	}
}

EM_JS_DEPS(system3_audio_deps, "$emscriptenRegisterAudioObject,$emscriptenGetAudioObject");

/* Read a single game file completely into RAM on the game pthread (safe for WASMFS Range IPC). */
std::vector<uint8_t> read_file_to_ram(const char* rel_path)
{
	if (!rel_path || !*rel_path)
		return {};
	auto fio = FILEIO::open(rel_path, FILEIO_READ_BINARY);
	if (!fio)
		return {};
	if (fio->seek(0, SEEK_END) != 0)
		return {};
	long sz = fio->tell();
	if (sz <= 0)
		return {};
	if (fio->seek(0, SEEK_SET) != 0)
		return {};
	std::vector<uint8_t> data(static_cast<size_t>(sz));
	if (!fio->read(data.data(), data.size()))
		return {};
	return data;
}

/* Convert raw PCM bytes to interleaved stereo float at g_sample_rate on the game pthread. */
std::vector<float> convert_pcm_to_device_float(const void* src, int src_bytes,
                                               SDL_AudioFormat fmt, Uint8 channels, int freq)
{
	if (!src || src_bytes <= 0 || freq <= 0 || channels < 1 || channels > 2)
		return {};
	SDL_AudioStream* stream = SDL_NewAudioStream(
		fmt, channels, freq, AUDIO_F32SYS, 2, g_sample_rate);
	if (!stream) {
		WARNING("SDL_NewAudioStream failed: %s", SDL_GetError());
		return {};
	}
	if (SDL_AudioStreamPut(stream, src, src_bytes) < 0) {
		WARNING("SDL_AudioStreamPut failed: %s", SDL_GetError());
		SDL_FreeAudioStream(stream);
		return {};
	}
	SDL_AudioStreamFlush(stream);
	int avail = SDL_AudioStreamAvailable(stream);
	std::vector<float> out;
	if (avail > 0) {
		out.resize(static_cast<size_t>(avail) / sizeof(float));
		int got = SDL_AudioStreamGet(stream, out.data(), static_cast<int>(out.size() * sizeof(float)));
		if (got > 0) {
			out.resize(static_cast<size_t>(got) / sizeof(float));
		} else {
			out.clear();
		}
	}
	SDL_FreeAudioStream(stream);
	return out;
}

std::vector<float> load_awav_pcm(Dri& archive, int page)
{
	std::vector<uint8_t> data = archive.load(page);
	if (data.empty())
		return {};
	SDL_AudioSpec spec;
	Uint8* wav = nullptr;
	Uint32 wavlen = 0;
	if (!SDL_LoadWAV_RW(SDL_RWFromConstMem(data.data(), static_cast<int>(data.size())),
	                    1, &spec, &wav, &wavlen)) {
		WARNING("SDL_LoadWAV_RW failed: %s", SDL_GetError());
		return {};
	}
	auto converted = convert_pcm_to_device_float(
		wav, static_cast<int>(wavlen), spec.format, spec.channels, spec.freq);
	SDL_FreeWAV(wav);
	return converted;
}

std::vector<float> load_amse_pcm(Dri& archive, int page)
{
	std::vector<uint8_t> data = archive.load(page);
	if (data.size() < 12)
		return {};
	uint32_t size = sdl::Swap32LE(*reinterpret_cast<uint32_t*>(&data[8]));
	if (size > data.size())
		size = static_cast<uint32_t>(data.size());
	std::vector<uint8_t> samples;
	if (size > 12)
		samples.reserve((size - 12) * 2);
	for (uint32_t i = 12; i < size; ++i) {
		samples.push_back(data[i] & 0xf0);
		samples.push_back((data[i] & 0x0f) << 4);
	}
	return convert_pcm_to_device_float(
		samples.data(), static_cast<int>(samples.size()), AUDIO_U8, 1, 8000);
}

std::vector<float> load_amus_pcm(Dri& archive, int page)
{
	std::vector<uint8_t> data = archive.load(page);
	if (data.empty())
		return {};
	size_t pos = 0;
	int freq = 8000;
	if (data.size() >= 16 && data[0] == 'M' && data[1] == 'P' &&
	    data[2] == 100 && data[3] == 0) {
		freq = (data[4] | (data[5] << 8)) * 100;
		pos = 16;
	}
	if (freq <= 0) {
		WARNING("Invalid PCM freq in AMUS.DAT page %d", page);
		return {};
	}
	std::vector<uint8_t> samples;
	while (pos < data.size() && data[pos] != 0) {
		samples.push_back(data[pos] & 0xf0);
		samples.push_back((data[pos] & 0x0f) << 4);
		pos++;
	}
	if (pos == data.size()) {
		WARNING("Unterminated PCM in AMUS.DAT page %d", page);
		return {};
	}
	return convert_pcm_to_device_float(
		samples.data(), static_cast<int>(samples.size()), AUDIO_U8, 1, freq);
}

} // namespace

MAKO::MAKO(const Config& config, const GameId& game_id)
	: use_fm(true),
	  current_music(0),
	  next_loop(0),
	  game_id(game_id)
{
	if (!config.playlist.empty())
		load_playlist(config.playlist.c_str());

	amus.open("AMUS.DAT");
	awav.open("AWAV.DAT");
	amse.open("AMSE.DAT");
	mda.open("AMUS.MDA");
	for (int i = 0; i < 100; ++i)
		cd_track[i] = 0;

	ensure_audio_worklet_started();
}

MAKO::~MAKO()
{
	stop_music();
	stop_pcm();
	for (const char* entry : playlist) {
		std::free(const_cast<char*>(entry));
	}
	playlist.clear();
}

bool MAKO::load_playlist(const char* path)
{
	if (!path || !*path)
		return false;
	auto fio = FILEIO::open(path, FILEIO_READ_BINARY);
	if (!fio) {
		WARNING("Cannot open playlist %s", path);
		return false;
	}
	for (;;) {
		int c = fio->getc();
		if (c == EOF)
			break;
		std::string line;
		while (c != EOF && c != '\n') {
			if (c != '\r') {
				line.push_back(c == '\\' ? '/' : static_cast<char>(c));
			}
			c = fio->getc();
		}
		playlist.push_back(line.empty() ? nullptr : strdup(line.c_str()));
	}
	return true;
}

void MAKO::play_music(int page)
{
	if (current_music == page)
		return;

	stop_music();

	size_t track = (page > 0 && page < 100) ? static_cast<size_t>(cd_track[page]) : 0;
	if (track && is_cd_available()) {
		if (track >= playlist.size() || !playlist[track])
			return;
		const char* file = playlist[track];
		std::vector<uint8_t> raw = read_file_to_ram(file);
		if (raw.empty()) {
			WARNING("Failed to read BGM track %s", file);
			return;
		}
		auto decoder = create_music_decoder_from_memory(file, std::move(raw));
		if (!decoder)
			return;
		auto stream = std::make_unique<MusicStream>(std::move(decoder), next_loop, g_sample_rate);
		if (!stream->is_open())
			return;
		lock_mixer();
		g_music = std::move(stream);
		unlock_mixer();
	} else if (use_fm) {
		std::vector<uint8_t> data = amus.load(page);
		if (data.empty())
			return;
		auto fm_stream = std::make_unique<FmStream>(g_sample_rate, std::move(data));
		lock_mixer();
		g_fm = std::move(fm_stream);
		unlock_mixer();
	}

	current_music = page;
	next_loop = 0;
}

void MAKO::stop_music()
{
	std::unique_ptr<MusicStream> old_music;
	std::unique_ptr<FmStream> old_fm;
	lock_mixer();
	old_music = std::move(g_music);
	old_fm = std::move(g_fm);
	unlock_mixer();
	/* old_music and old_fm are destroyed here outside the spinlock. */
	current_music = 0;
}

bool MAKO::check_music()
{
	lock_mixer();
	if (g_fm) {
		int mark = 0, loop = 0;
		g_fm->get_mark(&mark, &loop);
		unlock_mixer();
		return !loop;
	}
	if (g_music) {
		bool playing = g_music->is_playing();
		unlock_mixer();
		return playing;
	}
	unlock_mixer();
	return false;
}

void MAKO::get_mark(int* mark, int* loop)
{
	lock_mixer();
	if (g_fm) {
		g_fm->get_mark(mark, loop);
		unlock_mixer();
		return;
	}
	unlock_mixer();
	*mark = 0;
	*loop = 0;
}

void MAKO::play_pcm(int page, int loops)
{
	stop_pcm();

	std::vector<float> samples = load_awav_pcm(awav, page);
	if (samples.empty())
		samples = load_amse_pcm(amse, page);
	if (samples.empty())
		samples = load_amus_pcm(amus, page);
	if (samples.empty())
		return;

	auto pcm = std::make_unique<PcmStream>();
	pcm->samples = std::move(samples);
	pcm->frame_pos = 0;
	pcm->loops_remaining = loops ? loops : -1;
	pcm->playing = true;

	lock_mixer();
	g_pcm = std::move(pcm);
	unlock_mixer();
}

void MAKO::stop_pcm()
{
	std::unique_ptr<PcmStream> old_pcm;
	lock_mixer();
	old_pcm = std::move(g_pcm);
	unlock_mixer();
}

bool MAKO::check_pcm()
{
	lock_mixer();
	bool playing = g_pcm && g_pcm->playing;
	unlock_mixer();
	return playing;
}

bool MAKO::is_cd_available() const
{
	return !playlist.empty();
}

#endif /* __EMSCRIPTEN__ */
