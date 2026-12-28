#pragma once
/* Chimera's File > Encode Video: a video is an encode of a run, made in one
 * act. It asks for everything at once - the file, the ffmpeg command (or a
 * preset's), the two markers to encode between (both included), the size
 * (the machine's, or another, padded or stretched to it) and whether to
 * sync to the sound - then winds the run to the first marker, plays it as
 * fast as the machine goes, read only and keeping no state, pipes every
 * frame and its sound to ffmpeg as a NUT stream, closes the file and puts
 * the machine back on the frame it was on. A picture whose size changes
 * starts a new file (name_1.mp4), as Chimera's does, unless a size is asked
 * for or One file at the largest size is on. */

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "chimera/vm/session_vm.hpp"
#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class EncoderViewModel : public ViewModel
{
public:
	/* appDir: the program's folder, where the bundle keeps ffmpeg */
	EncoderViewModel(Dispatcher &dispatcher, SessionViewModel &session, std::string appDir);
	~EncoderViewModel() override;

	static const char *const kDefaultCommand;
	struct Preset
	{
		/* its name's key in the language tables */
		const char *key, *command;
	};
	static const std::vector<Preset> &presets();
	/* the word a command names Chimera's own encoder by, as in
	 * "-c:v chimera_16x": lossless H.264 at 16 times the size (H264Blocks).
	 * ffmpeg is told to copy what it is given */
	static const char *const kLossless16x;
	/* the container the command names (-f), as the file's extension; "" for none */
	static std::string extensionOf(const std::string &command);
	/* the shape of a pixel of a picture sw x sh that the machine shows at
	 * vw x vh, as {wide, high} in lowest terms ({1, 1} when it cannot be said) */
	static std::pair<int64_t, int64_t> pixelShape(int32_t sw, int32_t sh, int32_t vw, int32_t vh);
	/* how far an encode is, as Chimera's window says it:
	 * "frame 1,234 / 5,000   42 fps (avg 60 fps)   about 1m 3s remaining"
	 * when instantFramesPerSecond >= 0 (user-decided, 2026-12-21, issue 864),
	 * or a single speed when omitted (no time left said until average speed > 0) */
	static std::string progressText(int64_t done, int64_t total, double framesPerSecond, double instantFramesPerSecond = -1);
	/* Rolling 1-second frame-rate window for Encode Video's instant FPS */
	struct RecentRate
	{
		static constexpr double kWindowSeconds = 1.0;
		std::vector<std::pair<double, int64_t>> samples;
		void reset(double nowSeconds = 0.0, int64_t frames = 0);
		double update(double nowSeconds, int64_t frames);
	};
	/* the ffmpeg the encode runs: CHIMERA_FFMPEG, else beside the program,
	 * else the build's; "" when there is none */
	std::string ffmpegPath() const;

	Property<std::string> output, commandLine{kDefaultCommand}, preset;
	Property<int64_t> fromFrame{0}, toFrame{0};
	Property<bool> resize{false}, pad{false}, audioSync{true};
	/* the video's frame rate set by hand (issue 547): frames
	 * repeated to reach it, every frame of the game kept */
	Property<bool> changeFrameRate{false};
	Property<int64_t> frameRate{60};
	Property<int64_t> width{0}, height{0};
	/* One file at the largest size (user-decided, 2026-12-13, issue 815): with
	 * no size asked for, the range is played once first without encoding, to
	 * find its largest picture, and every frame is then written at that size,
	 * a smaller picture in the middle with borders (pad) or stretched to it.
	 * Off at first; nothing changes while a size is asked for (resize) */
	Property<bool> oneFile{false};
	/* Chimera's Capture OSD and Capture Lua: what is drawn over the picture
	 * is in the video too - the counters and messages with what scripts draw
	 * (OSD), or what scripts draw alone (Lua) */
	Property<bool> captureOsd{false}, captureLua{false};
	/* puts that over a picture of width x height, shown at shownWidth x
	 * shownHeight. Capture Lua: what scripts draw, at the picture's own
	 * size. Capture OSD (`osd`): the picture as the window shows it, at the
	 * size of its picture area, with the counters and messages, as
	 * Chimera's; width and height become that size, its pixels square. The
	 * window draws it, so the window sets this and it runs on the window's
	 * thread. Unset, nothing is put over the picture */
	std::function<void(std::vector<uint32_t> &pixels, int32_t &width, int32_t &height, double shownWidth, double shownHeight, bool osd)>
		compose;
	/* idle, encoding, done, stopped, failed */
	Property<std::string> phase{"idle"}, status;
	/* the step an encode is on: 0 none, 1 finding the largest picture, 2
	 * writing after that; an encode of one step stays 0 */
	Property<int64_t> step{0};
	Property<int64_t> framesDone{0}, frameCount{0};
	Property<double> framesPerSecond{0}, instantFramesPerSecond{0}, secondsLeft{0};
	/* the sound's peaks lately, 0 to 1 a side: the speakers are quiet while encoding */
	Property<double> levelLeft{0}, levelRight{0};
	/* the file last written, to open */
	Property<std::string> written;

private:
	/* the OSD is drawn over what scripts draw, so it is not had without it (Chimera's two boxes) */
	Connection osdTakesLua_, luaOffTakesOsd_, rateWatch_;
	class PresetRows : public RowModel
	{
	public:
		int64_t rowCount() const override { return static_cast<int64_t>(presets().size()); }
		int32_t columnCount() const override { return 2; }
		std::string columnName(int32_t column) const override { return column == 0 ? "key" : column == 1 ? "command" : ""; }
		Value cell(int64_t row, int32_t column) const override
		{
			if (row < 0 || row >= rowCount()) return {};
			const Preset &p = presets()[static_cast<size_t>(row)];
			return std::string(column == 0 ? p.key : p.command);
		}
	};
	struct Job;
	void poll();
	PresetRows presetRows_;
	SessionViewModel &session_;
	std::string appDir_;
	std::shared_ptr<Job> job_;
	/* a script paused writing (client.pause_av), shared with the encode under way */
	std::shared_ptr<std::atomic<bool>> avPaused_ = std::make_shared<std::atomic<bool>>(false);
	Connection commandWatch_;
	/* the file to write: the name given in the folder given, the command's extension */
	void suggestFile(const std::string &folder, const std::string &name);
	/* the project (or, with none, the game) the window last opened on, so
	 * that another one, or the same one saved under a new name, gets a file
	 * named for it (issue 816) */
	std::string openedFor_;
	bool opened_ = false;
};

} // namespace chimera::vm
