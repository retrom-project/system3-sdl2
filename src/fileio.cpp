/*
	ALICE SOFT SYSTEM 3 for Win32

	[ File I/O ]
*/

#include "fileio.h"
#include <vector>
#include <string.h>
#include <stdlib.h>
#include <sys/types.h>
#ifndef _WIN32
#include <dirent.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include "retrom_wasmfs.h"
#endif

std::string FILEIO::savedir = ".";

namespace {

std::string savefile_name(int index) {
	std::string name = "ASLEEP_A.DAT";
	name[7] += index - 1;
	return name;
}

std::string NormalizeSlashes(const char* filename) {
	std::string out(filename ? filename : "");
	for (char& ch : out) {
		if (ch == '\\')
			ch = '/';
	}
	while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
		out.erase(0, 2);
	}
	return out;
}

std::string FindFile(const std::string& dir, const char* filename) {
	std::string norm = NormalizeSlashes(filename);
	if (!norm.empty() && norm[0] == '/')
		return norm;

#ifdef __EMSCRIPTEN__
	// Retrom WASMFS /game and /save backends resolve path segments case-insensitively.
	return dir + "/" + norm;
#elif !defined(_WIN32)
	// Case-insensitive segment-by-segment resolution (supports subpaths like bgm/02.mp3).
	std::string cur = dir;
	size_t pos = 0;
	while (pos < norm.size()) {
		size_t slash = norm.find('/', pos);
		std::string part = (slash == std::string::npos)
			? norm.substr(pos)
			: norm.substr(pos, slash - pos);
		if (!part.empty() && part != ".") {
			std::string matched = part;
			DIR* d = opendir(cur.c_str());
			if (d) {
				while (struct dirent* entry = readdir(d)) {
					if (strcasecmp(part.c_str(), entry->d_name) == 0) {
						matched = entry->d_name;
						break;
					}
				}
				closedir(d);
			}
			cur += "/" + matched;
		}
		if (slash == std::string::npos)
			break;
		pos = slash + 1;
	}
	return cur;
#else
	return dir + "/" + norm;
#endif
}

} // namespace

void FILEIO::set_savedir(const std::string& dir)
{
	savedir = dir;
	while (!savedir.empty() && savedir.back() == '/')
		savedir.pop_back();
}

int FILEIO::stat_save(int index, struct stat* buf)
{
	return stat(FindFile(savedir, savefile_name(index).c_str()).c_str(), buf);
}

FILEIO::~FILEIO(void)
{
	fclose(fp);
#ifdef __EMSCRIPTEN__
	if (mode_ & FILEIO_WRITE_BINARY)
		retrom_save_flush_all();
#endif
}

// static
std::unique_ptr<FILEIO> FILEIO::open(const char *file_name, int mode)
{
	std::string path =
		FindFile((mode & FILEIO_SAVEDATA) ? savedir : ".", file_name);

	mode &= ~FILEIO_SAVEDATA;

	FILE* fp = NULL;
	if(mode == FILEIO_READ_BINARY) {
		fp = fopen(path.c_str(), "rb");
	} else if(mode == FILEIO_WRITE_BINARY) {
		fp = fopen(path.c_str(), "wb");
	}
	return fp ? std::unique_ptr<FILEIO>(new FILEIO(fp, mode)) : nullptr;
}

//static
std::unique_ptr<FILEIO> FILEIO::open_save(int index, int mode)
{
	return open(savefile_name(index).c_str(), mode | FILEIO_SAVEDATA);
}

std::string FILEIO::gets()
{
	std::string s;
	for (;;) {
		int c = getc();
		if (c == '\r' || c == EOF)
			break;
		if(c != '\n')
			s.push_back(c);
	}
	return s;
}

std::string FILEIO::read_string(size_t size) {
	std::vector<char> buf(size + 1);
	if (fread(buf.data(), size, 1, fp) != 1) {
		return std::string();
	}
	return std::string(buf.data());
}

bool FILEIO::write_string(const std::string& str, size_t size) {
	std::vector<char> buf(size);
	memcpy(buf.data(), str.c_str(), std::min(size, str.size()));
	return fwrite(buf.data(), size, 1, fp) == 1;
}
