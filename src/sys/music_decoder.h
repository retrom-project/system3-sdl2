#ifndef MUSIC_DECODER_H_
#define MUSIC_DECODER_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "sdl_compat.h"

struct DecodedChunk {
	const Uint8* data;
	int frames;
};

class MusicDecoder {
public:
	virtual ~MusicDecoder() = default;
	virtual bool is_open() const = 0;
	virtual const SDL_AudioSpec& spec() const = 0;
	virtual DecodedChunk decode(int max_frames) = 0;
	virtual void seek_start() = 0;
};

std::unique_ptr<MusicDecoder> create_music_decoder(const std::string& path);
std::unique_ptr<MusicDecoder> create_music_decoder_from_memory(
	const std::string& path_hint, std::vector<uint8_t> data);

#endif // MUSIC_DECODER_H_
