#include "music_decoder.h"
#include <algorithm>
#include <array>
#include <cctype>
#include "common.h"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
#include "stb_vorbis.h"

namespace {

class Mp3Decoder final : public MusicDecoder {
public:
	explicit Mp3Decoder(const std::string& path)
	{
		if (!drmp3_init_file(&mp3, path.c_str(), nullptr)) {
			WARNING("drmp3_init_file failed: %s", path.c_str());
			return;
		}
		initialized = true;
		spec_.freq = static_cast<int>(mp3.sampleRate);
		spec_.format = sdl::AudioS16;
		spec_.channels = static_cast<Uint8>(mp3.channels);
	}

	~Mp3Decoder() override
	{
		if (initialized)
			drmp3_uninit(&mp3);
	}

	bool is_open() const override { return initialized; }
	const SDL_AudioSpec& spec() const override { return spec_; }

	DecodedChunk decode(int max_frames) override
	{
		int cap = static_cast<int>(pcm.size() / std::max<Uint8>(1, spec_.channels));
		int want = std::min(max_frames, cap);
		int frames = static_cast<int>(drmp3_read_pcm_frames_s16(&mp3, want, pcm.data()));
		return { reinterpret_cast<const Uint8*>(pcm.data()), frames };
	}

	void seek_start() override { drmp3_seek_to_pcm_frame(&mp3, 0); }

private:
	drmp3 mp3{};
	SDL_AudioSpec spec_{};
	std::array<int16_t, 1024 * 2> pcm;
	bool initialized = false;
};

class Mp3MemoryDecoder final : public MusicDecoder {
public:
	explicit Mp3MemoryDecoder(std::vector<uint8_t> encoded)
		: raw_(std::move(encoded))
	{
		if (raw_.empty())
			return;
		if (!drmp3_init_memory(&mp3, raw_.data(), raw_.size(), nullptr)) {
			WARNING("drmp3_init_memory failed");
			return;
		}
		if (mp3.channels < 1 || mp3.channels > 2 || mp3.sampleRate == 0) {
			WARNING("Unsupported MP3 format: %u ch, %u Hz", mp3.channels, mp3.sampleRate);
			drmp3_uninit(&mp3);
			return;
		}
		initialized = true;
		spec_.freq = static_cast<int>(mp3.sampleRate);
		spec_.format = sdl::AudioS16;
		spec_.channels = static_cast<Uint8>(mp3.channels);
	}

	~Mp3MemoryDecoder() override
	{
		if (initialized)
			drmp3_uninit(&mp3);
	}

	bool is_open() const override { return initialized; }
	const SDL_AudioSpec& spec() const override { return spec_; }

	DecodedChunk decode(int max_frames) override
	{
		int cap = static_cast<int>(pcm.size() / std::max<Uint8>(1, spec_.channels));
		int want = std::min(max_frames, cap);
		int frames = static_cast<int>(drmp3_read_pcm_frames_s16(&mp3, want, pcm.data()));
		return { reinterpret_cast<const Uint8*>(pcm.data()), frames };
	}

	void seek_start() override { drmp3_seek_to_pcm_frame(&mp3, 0); }

private:
	std::vector<uint8_t> raw_;
	drmp3 mp3{};
	SDL_AudioSpec spec_{};
	std::array<int16_t, 1024 * 2> pcm;
	bool initialized = false;
};

class OggDecoder final : public MusicDecoder {
public:
	explicit OggDecoder(const std::string& path)
	{
		int error = 0;
		vorbis = stb_vorbis_open_filename(path.c_str(), &error, nullptr);
		if (!vorbis) {
			WARNING("stb_vorbis_open_filename failed: %s (error %d)", path.c_str(), error);
			return;
		}
		stb_vorbis_info info = stb_vorbis_get_info(vorbis);
		spec_.freq = static_cast<int>(info.sample_rate);
		spec_.format = sdl::AudioS16;
		spec_.channels = static_cast<Uint8>(info.channels);
	}

	~OggDecoder() override
	{
		if (vorbis)
			stb_vorbis_close(vorbis);
	}

	bool is_open() const override { return vorbis != nullptr; }
	const SDL_AudioSpec& spec() const override { return spec_; }

	DecodedChunk decode(int max_frames) override
	{
		int cap = static_cast<int>(pcm.size() / std::max<Uint8>(1, spec_.channels));
		int want = std::min(max_frames, cap);
		int frames = stb_vorbis_get_samples_short_interleaved(
			vorbis, spec_.channels, pcm.data(), want * spec_.channels);
		return { reinterpret_cast<const Uint8*>(pcm.data()), frames };
	}

	void seek_start() override { stb_vorbis_seek_start(vorbis); }

private:
	stb_vorbis* vorbis = nullptr;
	SDL_AudioSpec spec_{};
	std::array<int16_t, 1024 * 2> pcm;
};

class OggMemoryDecoder final : public MusicDecoder {
public:
	explicit OggMemoryDecoder(std::vector<uint8_t> encoded)
		: raw_(std::move(encoded))
	{
		if (raw_.empty())
			return;
		int error = 0;
		vorbis = stb_vorbis_open_memory(raw_.data(), static_cast<int>(raw_.size()), &error, nullptr);
		if (!vorbis) {
			WARNING("stb_vorbis_open_memory failed (error %d)", error);
			return;
		}
		stb_vorbis_info info = stb_vorbis_get_info(vorbis);
		if (info.channels < 1 || info.channels > 2 || info.sample_rate == 0) {
			WARNING("Unsupported OGG format: %d ch, %u Hz", info.channels, info.sample_rate);
			stb_vorbis_close(vorbis);
			vorbis = nullptr;
			return;
		}
		spec_.freq = static_cast<int>(info.sample_rate);
		spec_.format = sdl::AudioS16;
		spec_.channels = static_cast<Uint8>(info.channels);
	}

	~OggMemoryDecoder() override
	{
		if (vorbis)
			stb_vorbis_close(vorbis);
	}

	bool is_open() const override { return vorbis != nullptr; }
	const SDL_AudioSpec& spec() const override { return spec_; }

	DecodedChunk decode(int max_frames) override
	{
		int cap = static_cast<int>(pcm.size() / std::max<Uint8>(1, spec_.channels));
		int want = std::min(max_frames, cap);
		int frames = stb_vorbis_get_samples_short_interleaved(
			vorbis, spec_.channels, pcm.data(), want * spec_.channels);
		return { reinterpret_cast<const Uint8*>(pcm.data()), frames };
	}

	void seek_start() override { stb_vorbis_seek_start(vorbis); }

private:
	std::vector<uint8_t> raw_;
	stb_vorbis* vorbis = nullptr;
	SDL_AudioSpec spec_{};
	std::array<int16_t, 1024 * 2> pcm;
};

class WavDecoder final : public MusicDecoder {
public:
	explicit WavDecoder(const std::string& path)
	{
		if (!SDL_LoadWAV(path.c_str(), &spec_, &data, &data_size)) {
			WARNING("SDL_LoadWAV failed: %s: %s", path.c_str(), SDL_GetError());
			return;
		}
		frame_size = SDL_AUDIO_BITSIZE(spec_.format) / 8 * spec_.channels;
		if (data_size == 0 || frame_size <= 0)
			WARNING("Invalid or empty WAV file: %s", path.c_str());
	}

	explicit WavDecoder(const std::vector<uint8_t>& raw)
	{
		if (raw.empty())
			return;
		sdl::IOStream* rw = sdl::IOFromConstMem(raw.data(), raw.size());
		if (!rw) {
			WARNING("IOFromConstMem failed for WAV: %s", SDL_GetError());
			return;
		}
#if SYSTEM3_SDL_VERSION == 2
		if (!SDL_LoadWAV_RW(rw, 1, &spec_, &data, &data_size)) {
			WARNING("SDL_LoadWAV_RW failed: %s", SDL_GetError());
			return;
		}
#else
		if (!SDL_LoadWAV_IO(rw, true, &spec_, &data, &data_size)) {
			WARNING("SDL_LoadWAV_IO failed: %s", SDL_GetError());
			return;
		}
#endif
		frame_size = SDL_AUDIO_BITSIZE(spec_.format) / 8 * spec_.channels;
		if (data_size == 0 || frame_size <= 0)
			WARNING("Invalid or empty WAV memory buffer");
	}

	~WavDecoder() override
	{
		if (data)
			sdl::FreeWAV(data);
	}

	bool is_open() const override { return data_size > 0 && frame_size > 0; }
	const SDL_AudioSpec& spec() const override { return spec_; }

	DecodedChunk decode(int max_frames) override
	{
		size_t available_frames = (data_size - pos) / frame_size;
		int frames = static_cast<int>(std::min<size_t>(available_frames, max_frames));
		const Uint8* chunk_data = data + pos;
		pos += frames * frame_size;
		return { chunk_data, frames };
	}

	void seek_start() override { pos = 0; }

private:
	SDL_AudioSpec spec_{};
	Uint8* data = nullptr;
	Uint32 data_size = 0;
	size_t pos = 0;
	int frame_size = 0;
};

bool has_extension(const std::string& path, const char* ext)
{
	size_t len = strlen(ext);
	if (path.size() < len)
		return false;
	std::string tail = path.substr(path.size() - len);
	std::transform(tail.begin(), tail.end(), tail.begin(),
				   [](unsigned char c) { return std::tolower(c); });
	return tail == ext;
}

} // namespace

std::unique_ptr<MusicDecoder> create_music_decoder(const std::string& path)
{
	std::unique_ptr<MusicDecoder> decoder;
	if (has_extension(path, ".ogg") || has_extension(path, ".oga"))
		decoder = std::make_unique<OggDecoder>(path);
	else if (has_extension(path, ".wav"))
		decoder = std::make_unique<WavDecoder>(path);
	else
		decoder = std::make_unique<Mp3Decoder>(path);
	if (!decoder->is_open())
		return nullptr;
	return decoder;
}

std::unique_ptr<MusicDecoder> create_music_decoder_from_memory(
	const std::string& path_hint, std::vector<uint8_t> data)
{
	if (data.empty())
		return nullptr;
	std::unique_ptr<MusicDecoder> decoder;
	if (has_extension(path_hint, ".ogg") || has_extension(path_hint, ".oga"))
		decoder = std::make_unique<OggMemoryDecoder>(std::move(data));
	else if (has_extension(path_hint, ".wav"))
		decoder = std::make_unique<WavDecoder>(data);
	else
		decoder = std::make_unique<Mp3MemoryDecoder>(std::move(data));
	if (!decoder->is_open())
		return nullptr;
	return decoder;
}
