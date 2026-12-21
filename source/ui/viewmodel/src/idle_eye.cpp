#include "chimera/vm/idle_eye.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace chimera::vm {

namespace {
/* how bright the mark gets at its brightest pixel, out of 255 */
constexpr float kOpacity = 0.10f;
/* and while it snows: bright enough that a flake behind it is plainly hidden */
constexpr float kSnowOpacity = 0.32f;
/* the mark's height as a fraction of the screen */
constexpr float kMarkScale = 0.62f;
/* the eye within the mark, in the art: the central oval and its pupil, the
 * part that moves; the four slabs around it stay */
constexpr float kEyeLeft = 62.0f / 160.0f, kEyeRight = 98.0f / 160.0f;
constexpr float kEyeTop = 41.0f / 160.0f, kEyeBottom = 118.0f / 160.0f;
/* below this the art is pupil rather than iris */
constexpr float kPupilDarkerThan = 0.35f;
/* how far the oval may slide, in the art's pixels */
constexpr float kMaxGaze = 12.0f;
constexpr double kPi = 3.14159265358979323846;
/* the falling snow: how many flakes, the tallest a pile may be on the eye, and
 * the steepest its sides may stand (both in pixels of the 480 x 360 picture) */
constexpr int kFlakes = 220;
constexpr float kPileMax = 14.0f, kRepose = 1.2f;
/* where the eye is solid enough to hold snow */
constexpr float kSolid = 0.30f;
/* flakes smaller than this fall behind the eye, the rest in front of it */
constexpr float kBehindRadius = 1.5f;

float smooth(float t) { return t * t * (3.0f - 2.0f * t); }
} // namespace

IdleEyeViewModel::IdleEyeViewModel(Dispatcher &dispatcher) : ViewModel("idleEye", dispatcher)
{
	expose("drawn", "pictures made so far (a still eye makes none)", drawn);
	picture("eye", "the faint Chimera mark shown while nothing is open", eye, eyeChanged);
	dayOfYear = [] {
		const std::time_t now = std::time(nullptr);
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &now);
#else
		localtime_r(&now, &local);
#endif
		return local.tm_yday + 1;
	};
	expose("fallingSnowWhen", "snow falling over the mark while nothing is open: 0 never, 1 always, 2 the week of Christmas "
		"(December 20th to 26th)", fallingSnowWhen, true);
	expose("fallingSnowPiles", "whether the falling snow piles up on top of the eye; the far flakes fall behind the eye either "
		"way and the near ones in front of it", fallingSnowPiles, true);
	command("tick", "a sixtieth of a second on; gaze is the pointer's place, -1 hard left to +1 hard right",
		{"gaze"}, [this](const Args &a, std::string &error) -> Value {
			double g = 0;
			if (!arg(a, 0, g, error)) return {};
			return tick(g);
		});
}

void IdleEyeViewModel::setMark(int32_t size, const std::vector<uint32_t> &argb)
{
	if (size <= 0 || argb.size() < static_cast<size_t>(size) * size) return;
	srcSize_ = size;
	still_.assign(static_cast<size_t>(size) * size, 0.0f);
	eye_.assign(static_cast<size_t>(size) * size, 0.0f);
	for (int32_t y = 0; y < size; y++)
	{
		const float v = y / static_cast<float>(size);
		for (int32_t x = 0; x < size; x++)
		{
			const uint32_t p = argb[static_cast<size_t>(y) * size + x];
			const float a = (p >> 24) / 255.0f, r = ((p >> 16) & 0xFF) / 255.0f, g = ((p >> 8) & 0xFF) / 255.0f, b = (p & 0xFF) / 255.0f;
			if (a <= 0.0f) continue;
			/* some of the art's own shading kept, so the blocks do not flatten into one silhouette */
			const float lum = (r + g + b) / 3.0f;
			const float shaded = a * (0.40f + 0.45f * lum);
			const float u = x / static_cast<float>(size);
			const size_t at = static_cast<size_t>(y) * size + x;
			if (u >= kEyeLeft && u <= kEyeRight && v >= kEyeTop && v <= kEyeBottom)
				/* the pupil is the darkest part of the art, and dark cannot be seen
				 * against black: here it is the brightest, so the oval does not
				 * slide about as a hollow ring */
				eye_[at] = lum < kPupilDarkerThan ? a * 0.8f : shaded;
			else
				still_[at] = shaded;
		}
	}
	drawnKey_ = -1;
}

/* December 20th to 26th: days 354 to 360 in a year of 365 */
bool IdleEyeViewModel::christmasWeek() const
{
	if (!dayOfYear) return false;
	const int day = dayOfYear();
	return day >= 354 && day <= 360;
}

bool IdleEyeViewModel::fallingSnowing() const
{
	if (fallingSnowWhen.get() == 1) return true;
	return fallingSnowWhen.get() == 2 && christmasWeek();
}

bool IdleEyeViewModel::tick(double gaze)
{
	const bool falling = fallingSnowing();
	/* the eye is drawn brighter under snow, so it is drawn again when that changes */
	if (falling != brightEye_)
	{
		brightEye_ = falling;
		drawnKey_ = -1;
	}
	/* the snow stopped: the eye is drawn again on its own */
	if (wasFalling_ && !falling)
	{
		wasFalling_ = false;
		drawnKey_ = -1;
		std::fill(pile_.begin(), pile_.end(), 0.0f);
	}
	gazeTarget_ = static_cast<float>(std::clamp(gaze, -1.0, 1.0));
	animate();
	/* a still eye is the same picture: drawn again only when it would change */
	const int key = (static_cast<int>(lid_ * 255.0f) << 16) | ((static_cast<int>((gaze_ + 1.0f) * 127.0f) & 0xFF) << 8) | breath();
	const bool eyeChangedNow = key != drawnKey_ && (srcSize_ != 0 || falling);
	if (eyeChangedNow)
	{
		drawnKey_ = key;
		draw();
		findSurface();
	}
	if (falling)
	{
		/* the snow moves every turn, so a picture is made every turn */
		wasFalling_ = true;
		if (flakes_.empty())
		{
			flakes_.resize(kFlakes);
			for (Flake &f : flakes_) spawn(f, true);
		}
		const bool piling = fallingSnowPiles.get();
		fall(piling);
		compose(piling);
		eye.publish(out_.data(), kWidth, kHeight, kWidth, kHeight);
		drawn.set(drawn.get() + 1);
		eyeChanged.emit();
		return true;
	}
	if (!eyeChangedNow) return false;
	eye.publish(buffer_.data(), kWidth, kHeight, kWidth, kHeight);
	drawn.set(drawn.get() + 1);
	eyeChanged.emit();
	return true;
}

/* a slow rise and fall in brightness, so a still eye is not a dead one: 0..15 */
int IdleEyeViewModel::breath() const
{
	return static_cast<int>(7.5 * (1.0 + std::sin(frame_ * 2.0 * kPi / 420.0)));
}

void IdleEyeViewModel::animate()
{
	frame_++;
	/* the eye eases to where it was pointed, so a glance lands; settled, it snaps */
	const float d = gazeTarget_ - gaze_;
	gaze_ = std::fabs(d) < 0.004f ? gazeTarget_ : gaze_ + d * 0.18f;
	switch (doing_)
	{
	case Act::Waiting:
		if (--wait_ > 0) break;
		begin(Act::Closing, next(3, 6));
		break;
	case Act::Closing:
		lid_ = 1.0f - ease();
		if (done()) begin(Act::Opening, next(4, 8));
		break;
	case Act::Opening:
		lid_ = ease();
		if (done())
		{
			lid_ = 1.0f;
			/* blinks sometimes come in pairs, the way real ones do */
			if (next(0, 100) < 22) begin(Act::Closing, next(3, 6));
			else wait();
		}
		break;
	}
}

void IdleEyeViewModel::begin(Act act, int steps)
{
	doing_ = act;
	step_ = 0;
	stepsTotal_ = std::max(1, steps);
}

void IdleEyeViewModel::wait()
{
	doing_ = Act::Waiting;
	wait_ = next(90, 320);
}

float IdleEyeViewModel::ease() const
{
	return smooth(std::min(1.0f, static_cast<float>(step_) / static_cast<float>(stepsTotal_)));
}

void IdleEyeViewModel::draw()
{
	std::fill(buffer_.begin(), buffer_.end(), 0u);
	std::fill(cover_.begin(), cover_.end(), 0.0f);
	if (lid_ <= 0.01f || srcSize_ == 0) return;
	const float mark = kHeight * kMarkScale;
	const float left = (kWidth - mark) / 2.0f, top = (kHeight - mark) / 2.0f;
	const float midline = top + mark / 2.0f;
	const float scale = srcSize_ / mark;
	const float gaze = gaze_ * kMaxGaze;
	const float bright = 255.0f * (brightEye_ ? kSnowOpacity : kOpacity) * (0.85f + breath() / 100.0f);
	/* the lid squashes the mark towards its midline, so more of the art falls
	 * into each row the further it closes: averaged, or a closing eye crawls */
	const int rows = std::min(8, std::max(1, static_cast<int>(std::ceil(1.0f / lid_))));
	const int y0 = std::max(0, static_cast<int>(midline - mark * lid_ / 2.0f) - 1);
	const int y1 = std::min(kHeight - 1, static_cast<int>(midline + mark * lid_ / 2.0f) + 1);
	const int x0 = std::max(0, static_cast<int>(left) - 1);
	const int x1 = std::min(kWidth - 1, static_cast<int>(left + mark) + 1);
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++)
		{
			const float sx = (x + 0.5f - left) * scale;
			float value = 0.0f;
			for (int s = 0; s < rows; s++)
			{
				const float dy = y + (s + 0.5f) / rows;
				const float sy = ((dy - midline) / lid_ + mark / 2.0f) * scale;
				value += sample(still_, sx, sy) + sample(eye_, sx - gaze, sy);
			}
			value /= rows;
			if (value <= 0.004f) continue;
			const uint32_t level = static_cast<uint32_t>(std::min(255, static_cast<int>(value * bright)));
			cover_[static_cast<size_t>(y) * kWidth + x] = std::min(1.0f, value);
			buffer_[static_cast<size_t>(y) * kWidth + x] = 0xFF000000u | (level << 16) | (level << 8) | level;
		}
}

/* a bilinear read of the art, in its pixels; outside it is nothing */
float IdleEyeViewModel::sample(const std::vector<float> &mask, float x, float y) const
{
	x -= 0.5f;
	y -= 0.5f;
	const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
	if (xi < -1 || yi < -1 || xi >= srcSize_ || yi >= srcSize_) return 0.0f;
	const float fx = x - xi, fy = y - yi;
	auto at = [&](int px, int py) {
		return px < 0 || py < 0 || px >= srcSize_ || py >= srcSize_ ? 0.0f : mask[static_cast<size_t>(py) * srcSize_ + px];
	};
	return at(xi, yi) * (1 - fx) * (1 - fy) + at(xi + 1, yi) * fx * (1 - fy) + at(xi, yi + 1) * (1 - fx) * fy + at(xi + 1, yi + 1) * fx * fy;
}

/* the topmost solid pixel of the eye in each column: what snow lands on */
void IdleEyeViewModel::findSurface()
{
	for (int x = 0; x < kWidth; x++)
	{
		surface_[x] = -1;
		for (int y = 0; y < kHeight; y++)
			if (cover_[static_cast<size_t>(y) * kWidth + x] > kSolid)
			{
				surface_[x] = y;
				break;
			}
	}
}

/* a flake of a random depth: the near ones are big, bright and quick */
void IdleEyeViewModel::spawn(Flake &f, bool anywhere)
{
	auto unit = [this] { return std::uniform_real_distribution<float>(0.0f, 1.0f)(flakeRng_); };
	const float depth = std::pow(unit(), 1.5f);
	f.radius = 0.8f + 1.4f * depth;
	f.speed = 0.5f + 1.1f * depth;
	f.alpha = 0.45f + 0.55f * depth;
	f.sway = 2.0f + 9.0f * unit();
	f.rate = 0.010f + 0.020f * unit();
	f.phase = static_cast<float>(unit() * 2.0 * kPi);
	f.x = unit() * kWidth;
	f.y = anywhere ? unit() * kHeight : -f.radius - unit() * 12.0f;
}

/* a flake that lands adds its snow to the columns it covers */
void IdleEyeViewModel::settle(const Flake &f)
{
	float x = std::fmod(f.x + f.sway * std::sin(f.phase), static_cast<float>(kWidth));
	if (x < 0) x += kWidth;
	const int half = static_cast<int>(std::ceil(f.radius));
	const float mass = f.radius * f.radius * 6.0f;
	float total = 0.0f;
	for (int c = static_cast<int>(x) - half; c <= static_cast<int>(x) + half; c++)
		if (c >= 0 && c < kWidth && surface_[c] >= 0) total += 1.0f - std::fabs(c + 0.5f - x) / (half + 1.0f);
	if (total <= 0.0f) return;
	for (int c = static_cast<int>(x) - half; c <= static_cast<int>(x) + half; c++)
		if (c >= 0 && c < kWidth && surface_[c] >= 0)
			pile_[c] = std::min(kPileMax, pile_[c] + mass * (1.0f - std::fabs(c + 0.5f - x) / (half + 1.0f)) / total);
}

/* a pile slumps where it is steeper than snow stands, and sheds over an edge */
void IdleEyeViewModel::relax()
{
	const bool forward = (frame_ & 1) == 0;
	for (int i = 0; i < kWidth - 1; i++)
	{
		const int x = forward ? i : kWidth - 2 - i;
		const bool a = surface_[x] >= 0, b = surface_[x + 1] >= 0;
		if (a && b)
		{
			const float topA = surface_[x] - pile_[x], topB = surface_[x + 1] - pile_[x + 1];
			const float diff = topB - topA;
			if (std::fabs(diff) <= kRepose) continue;
			const float move = (std::fabs(diff) - kRepose) * 0.25f;
			/* from the higher to the lower, no more than the higher has */
			const int from = diff > 0 ? x : x + 1, to = diff > 0 ? x + 1 : x;
			const float amount = std::min(move, pile_[from]);
			pile_[from] -= amount;
			pile_[to] = std::min(kPileMax, pile_[to] + amount);
		}
		else if (a != b)
		{
			/* over the edge of the eye */
			float &p = pile_[a ? x : x + 1];
			p = std::max(0.0f, p - 0.12f);
		}
	}
	for (int x = 0; x < kWidth; x++)
		if (surface_[x] < 0) pile_[x] *= 0.8f;
}

/* one turn of the snow: flakes drift down and sway, and on the eye they land */
void IdleEyeViewModel::fall(bool piling)
{
	for (Flake &f : flakes_)
	{
		f.y += f.speed;
		f.phase += f.rate;
		/* only a flake in front of the eye can land on it */
		if (piling && f.radius >= kBehindRadius)
		{
			float x = std::fmod(f.x + f.sway * std::sin(f.phase), static_cast<float>(kWidth));
			if (x < 0) x += kWidth;
			const int c = std::min(kWidth - 1, static_cast<int>(x));
			if (surface_[c] >= 0)
			{
				const float top = surface_[c] - pile_[c];
				if (f.y + f.radius * 0.6f >= top && f.y < top + 6.0f)
				{
					settle(f);
					spawn(f, false);
					continue;
				}
			}
		}
		if (f.y - f.radius > kHeight) spawn(f, false);
	}
	if (piling) relax();
}

/* the eye and the snow in one picture */
void IdleEyeViewModel::compose(bool piling)
{
	std::fill(snowAlpha_.begin(), snowAlpha_.end(), 0.0f);
	std::fill(snowBehind_.begin(), snowBehind_.end(), 0.0f);
	for (const Flake &f : flakes_)
	{
		float x = std::fmod(f.x + f.sway * std::sin(f.phase), static_cast<float>(kWidth));
		if (x < 0) x += kWidth;
		/* a soft disc, so a flake moves smoothly between pixels; a flake at the
		 * edge is drawn again on the other side */
		const int y0 = std::max(0, static_cast<int>(std::floor(f.y - f.radius - 1.0f)));
		const int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(f.y + f.radius + 1.0f)));
		for (int wrap = -1; wrap <= 1; wrap++)
		{
			const float cx = x + wrap * kWidth;
			const int x0 = std::max(0, static_cast<int>(std::floor(cx - f.radius - 1.0f)));
			const int x1 = std::min(kWidth - 1, static_cast<int>(std::ceil(cx + f.radius + 1.0f)));
			for (int py = y0; py <= y1; py++)
				for (int px = x0; px <= x1; px++)
				{
					const float dx = px + 0.5f - cx, dy = py + 0.5f - f.y;
					const float c = std::clamp(f.radius + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f) * f.alpha;
					if (c <= 0.0f) continue;
					float &a = (f.radius < kBehindRadius ? snowBehind_ : snowAlpha_)[static_cast<size_t>(py) * kWidth + px];
					a = a + c - a * c;
				}
		}
	}
	if (piling)
	{
		/* the piles, their sides smoothed so they are drawn as drifts */
		for (int x = 0; x < kWidth; x++)
		{
			if (surface_[x] < 0) continue;
			const float left = pile_[std::max(0, x - 1)], right = pile_[std::min(kWidth - 1, x + 1)];
			const float height = (left + 2.0f * pile_[x] + right) / 4.0f;
			if (height < 0.05f) continue;
			const float top = surface_[x] - height;
			for (int y = std::max(0, static_cast<int>(std::floor(top))); y < surface_[x]; y++)
			{
				const float c = std::min(1.0f, y + 1.0f - top) * 0.92f;
				float &a = snowAlpha_[static_cast<size_t>(y) * kWidth + x];
				a = a + c - a * c;
			}
		}
	}
	const size_t count = out_.size();
	for (size_t i = 0; i < count; i++)
	{
		const float eyeLevel = static_cast<float>(buffer_[i] & 0xFF);
		/* the far flakes are behind the eye: where the eye is, it hides them; then the eye, then the near flakes and the piles */
		const float behind = snowBehind_[i] * (1.0f - std::min(1.0f, cover_[i] / 0.8f));
		const float under = eyeLevel + (255.0f - eyeLevel) * behind;
		const uint32_t level = static_cast<uint32_t>(std::min(255.0f, under + (255.0f - under) * snowAlpha_[i]));
		out_[i] = 0xFF000000u | level << 16 | level << 8 | level;
	}
}

} // namespace chimera::vm
