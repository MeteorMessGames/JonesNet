// Captions for the CD version's spoken lines (Settings > Sound > Captions). The CD scripts only play the speech, and the
// CD data dropped the texts the floppy release printed for those lines. captions.txt ("<clip number><TAB><text>
// [<TAB>bubble|box[<TAB>as spoken]]" per line, made by tools/make_captions.py from the floppy texts and a transcript of each clip) sits
// beside the program or in the CD folder; it is game text, so it is not part of the source tree. "bubble": the floppy
// showed the line in a speech bubble with its tail at the clerk; "box" (or no third column): the same bubble, centred.
#pragma once
#include "audio.h"
#include "graphics.h"
#include "vm.h"
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace jones {

class Captions {
public:
	// Reads the first captions.txt found in dirs ("" = the working folder); false if none.
	bool load(const std::vector<std::string> &dirs) {
		for (const std::string &d : dirs) {
			std::ifstream f(d.empty() ? std::string("captions.txt") : d + "/captions.txt");
			if (!f) continue;
			std::string line;
			while (std::getline(f, line)) {
				if (!line.empty() && line.back() == '\r') line.pop_back();
				size_t tab = line.find('\t');
				if (line.empty() || line[0] == '#' || tab == std::string::npos) continue;
				std::string text = line.substr(tab + 1);
				// <text>[<TAB>bubble|box[<TAB>the words as spoken on the CD, where they differ]]
				std::vector<std::string> col;
				for (size_t a = 0;;) { size_t b = text.find('\t', a); col.push_back(text.substr(a, b == std::string::npos ? b : b - a)); if (b == std::string::npos) break; a = b + 1; }
				Line ln;
				ln.text = col[0];
				ln.tail = col.size() > 1 && col[1] == "bubble";
				ln.spoken = col.size() > 2 && !col[2].empty() ? col[2] : col[0];
				_map[atoi(line.c_str())] = ln;
			}
			return true;
		}
		return false;
	}
	size_t size() const { return _map.size(); }
	struct Line { std::string text, spoken; bool tail = false; };   // text: the floppy's wording; spoken: as said on the CD
	Line forClip(int n) const {
		auto it = _map.find(n);
		return it == _map.end() ? Line() : it->second;
	}
private:
	std::map<int, Line> _map;
};

// The caption to show now: the line of the clip being spoken, with the game state BubbleWindow.open reads (script
// 113; global numbers from Main.sc). The buildings set the clerk's tail (440 tail cel number, 441/442 its tip) and the
// colour scheme (proc0_17: 511 text, 512 fill, 513 view 0 loop) whether or not anything is printed.
inline Graphics::CaptionInfo captionNow(const Captions &caps, SoundSystem &snd, Vm &vm, bool asSpoken = false) {
	Graphics::CaptionInfo c;
	const int n = snd.speechNumber();
	if (n < 0) return c;
	const Captions::Line ln = caps.forClip(n);
	if (ln.text.empty()) return c;
	auto gl = [&](int i) { return (int)vm.global(i).s(); };
	c.text = asSpoken ? ln.spoken : ln.text;
	c.tail = ln.tail && snd.talkerClip == n;   // spoken by a talker on screen (the clerk): the floppy pointed the tail at them
	c.tNum = gl(440); c.tailX = gl(441); c.tailY = gl(442);
	c.loop = gl(513) >= 5 && gl(513) <= 8 ? gl(513) : 5;
	c.font = gl(22) > 0 ? gl(22) : 1;
	c.drawTail = gl(534) < 2;
	if (!gl(535) || gl(439)) { c.color = gl(511); c.back = gl(512); }   // else the script's palFIND colours
	return c;
}

} // namespace jones
