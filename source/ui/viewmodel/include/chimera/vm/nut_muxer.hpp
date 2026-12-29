#pragma once
/* The NUT container, written as a stream: the picture as raw BGRA (or as
 * H.264 made here) and the sound as 16-bit PCM, interleaved by time - what
 * the encode hands ffmpeg on its standard input. Chimera's NUT muxer. */

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace chimera::vm {

class NutMuxer
{
public:
	using Sink = std::function<bool(const uint8_t *data, size_t size)>;
	/* the frame rate as a fraction, the sound's rate and channels, and the
	 * shape of a pixel (sarNum:sarDen, wide to high); the headers are
	 * written at once. With h264Headers (H264Blocks::headers) the picture is
	 * H.264 of width x height, each frame given to writeH264 */
	NutMuxer(int32_t width, int32_t height, int64_t fpsNum, int64_t fpsDen, int32_t sampleRate, int32_t channels, Sink sink,
		int64_t sarNum = 1, int64_t sarDen = 1, const std::vector<uint8_t> &h264Headers = {});
	/* a frame's pixels, width * height of them */
	bool writeVideo(const uint32_t *pixels, size_t count);
	/* a frame's H.264, and whether it stands alone */
	bool writeH264(const std::vector<uint8_t> &frame, bool key);
	/* interleaved samples, a channel each in turn */
	bool writeAudio(const int16_t *samples, size_t count);
	/* the ends of both streams, and everything still waiting */
	bool finish();
	bool failed() const { return failed_; }

private:
	struct Frame
	{
		std::vector<uint8_t> bytes;
		uint64_t pts, num, den;
	};
	static bool atOrBefore(const Frame &a, const Frame &b);
	Frame makeFrame(const uint8_t *payload, size_t size, uint64_t pts, uint64_t num, uint64_t den, int streamIndex, bool key = true);
	bool queueVideo(const uint8_t *payload, size_t size, bool key);
	bool emit(const std::vector<uint8_t> &bytes);
	Sink sink_;
	int64_t fpsNum_, fpsDen_;
	int32_t sampleRate_, channels_;
	uint64_t videoPts_ = 0, audioPts_ = 0;
	bool videoDone_ = false, audioDone_ = false, failed_ = false;
	std::deque<Frame> videoQueue_, audioQueue_;
};

} // namespace chimera::vm
