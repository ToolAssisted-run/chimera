#pragma once
/* The machine's picture on its way to the window. The emulation thread hands
 * in each frame; the window copies out the newest one when it next draws. */

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace chimera::vm {

class Picture
{
public:
	struct Frame
	{
		int32_t width = 0, height = 0;
		/* BGRA, width * height, every A 0xFF */
		std::vector<uint32_t> pixels;
		/* the size the picture is shown at, at 1x: the machine's declared
		 * size, or its own height at the shape the core says it is now, as
		 * Chimera's virtual size; 0 for its own pixels */
		double shownWidth = 0, shownHeight = 0;
		uint64_t serial = 0;
		/* its shape, width over height */
		double aspect() const
		{
			if (shownWidth > 0 && shownHeight > 0) return shownWidth / shownHeight;
			return width > 0 && height > 0 ? static_cast<double>(width) / height : 4.0 / 3.0;
		}
	};

	/* any thread. The picture is made in a block of its own, outside the
	 * lock the window reads with, and only handed over under it: made under
	 * it, the machine making the next picture and the window copying out the
	 * last one each waited out the other's whole pass over the pixels, 8 MB
	 * at 1080p (issue 771). */
	void publish(const uint32_t *pixels, int32_t width, int32_t height, double shownWidth, double shownHeight)
	{
		std::lock_guard<std::mutex> making(publishing_);
		const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
		std::shared_ptr<std::vector<uint32_t>> block = freeBlock();
		block->resize(n);
		/* the fourth byte is the core's to leave as it likes, and the window
		 * draws it as it comes: a desktop that takes it as see-through
		 * (Wayland's) showed what was behind the window through the picture
		 * (issue 393) */
		uint32_t *to = block->data();
		for (size_t i = 0; i < n; i++) to[i] = pixels[i] | 0xFF000000u;
		{
			std::lock_guard<std::mutex> lock(m_);
			block.swap(pixels_);
			frame_.width = width;
			frame_.height = height;
			frame_.shownWidth = shownWidth;
			frame_.shownHeight = shownHeight;
			frame_.serial++;
		}
		/* the one it replaced, to make a later picture in once nobody holds it */
		if (block != nullptr && spare_.size() < SpareBlocks) spare_.push_back(std::move(block));
	}

	/* any thread: no picture, as before any machine has drawn one */
	void clear()
	{
		std::shared_ptr<std::vector<uint32_t>> gone;
		std::lock_guard<std::mutex> lock(m_);
		gone.swap(pixels_);
		frame_.width = frame_.height = 0;
		frame_.shownWidth = frame_.shownHeight = 0;
		frame_.serial++;
	}

	/* any thread: copies the newest frame out when it is newer than `have` */
	bool takeIfNewer(uint64_t have, Frame &out) const
	{
		std::shared_ptr<const std::vector<uint32_t>> pixels;
		if (!take(have, out, pixels)) return false;
		if (pixels != nullptr) out.pixels.assign(pixels->begin(), pixels->end());
		else out.pixels.clear();
		return true;
	}

	/* any thread: the newest frame's pixels copied straight to where `into`
	 * says for its size (rows of `width` pixels, one after another), when it
	 * is newer than `have`; its size and serial in `out`, whose own pixels are
	 * left as they are. The window's picture: copied once, into an image it
	 * keeps, rather than out and then again into a new image (issue 568) */
	bool takeIfNewer(uint64_t have, Frame &out, const std::function<uint32_t *(int32_t width, int32_t height)> &into) const
	{
		std::shared_ptr<const std::vector<uint32_t>> pixels;
		if (!take(have, out, pixels)) return false;
		if (out.width > 0 && out.height > 0 && pixels != nullptr)
			if (uint32_t *to = into(out.width, out.height))
				std::memcpy(to, pixels->data(), pixels->size() * sizeof(uint32_t));
		return true;
	}

	/* any thread: how many blocks publish() has had to make (for the tests) */
	uint64_t blocksMade() const { return blocksMade_.load(); }

private:
	/* A frame's pixels, once handed over, are never written again: whoever
	 * holds them can read them with no lock, and a block is made into a
	 * picture again only when nobody else does. */
	static constexpr size_t SpareBlocks = 3;
	mutable std::mutex m_;
	Frame frame_; /* its size and serial; its pixels are pixels_ */
	std::shared_ptr<std::vector<uint32_t>> pixels_;
	std::mutex publishing_; /* taken before m_, never after */
	std::vector<std::shared_ptr<std::vector<uint32_t>>> spare_; /* publishing_'s */
	std::atomic<uint64_t> blocksMade_{0};

	/* the newest frame's size, serial and pixels, when it is newer than `have` */
	bool take(uint64_t have, Frame &out, std::shared_ptr<const std::vector<uint32_t>> &pixels) const
	{
		std::lock_guard<std::mutex> lock(m_);
		if (frame_.serial == have) return false;
		out.width = frame_.width;
		out.height = frame_.height;
		out.shownWidth = frame_.shownWidth;
		out.shownHeight = frame_.shownHeight;
		out.serial = frame_.serial;
		pixels = pixels_;
		return true;
	}

	/* publishing_ held: a spare block nobody else holds, or a new one */
	std::shared_ptr<std::vector<uint32_t>> freeBlock()
	{
		for (auto it = spare_.begin(); it != spare_.end(); ++it)
			if (it->use_count() == 1)
			{
				/* whoever let go of it last finished reading it first */
				std::atomic_thread_fence(std::memory_order_acquire);
				std::shared_ptr<std::vector<uint32_t>> block = std::move(*it);
				spare_.erase(it);
				return block;
			}
		blocksMade_++;
		return std::make_shared<std::vector<uint32_t>>();
	}
};

} // namespace chimera::vm
