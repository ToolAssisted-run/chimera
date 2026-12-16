/* media_fat12.cpp - FAT12 floppy images (1.44 MB, 1.2 MB, 720 KB, 360 KB), written reproducibly.
 *
 * The oldest format here and the least forgiving: standard IBM PC floppy
 * geometries with two copies of a 12-bit allocation table, a fixed root
 * directory, and 8.3 names in a character set that predates lowercase being
 * uncontroversial. What fits, fits; what does not is refused with the number,
 * because a floppy that silently held two thirds of a game would be worse than
 * no floppy.
 *
 * REPRODUCIBLE for the same reasons as the others, and one more of its own: the
 * volume serial number. DOS wrote the time of formatting there, which is
 * exactly the kind of thing that makes two identical disks hash differently, so
 * it is fixed. Dates on entries are fixed, the order is the same byte-wise sort
 * the rest of the packer uses, and the image is written whole - no gaps left
 * with whatever the allocator had lying around.
 *
 * 8.3 AND NOTHING ELSE. Long file names are an extension layered on top of this
 * directory format as a run of hidden entries, and they bring their own
 * checksum and ordering rules; a name that has to be shortened is shortened the
 * same way every time instead, with a ~1 counter that comes from the sorted
 * order rather than from the order a directory happened to be read in.
 */
#include "media_maker.hpp"
#include "language.hpp"
#include "file_io.hpp"

#include "sha1.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace chimera {
namespace {

constexpr uint32_t kSectorSize = 512;
constexpr uint32_t kReserved = 1;
constexpr uint32_t kFatCount = 2;

struct Fat12Geometry
{
	uint32_t sizeKb;
	uint32_t totalSectors;
	uint32_t cyls;
	uint32_t heads;
	uint32_t spt;
	uint32_t spc;
	uint32_t rootEntries;
	uint32_t sectorsPerFat;
	uint8_t media;
	const char *label;
};

constexpr Fat12Geometry kFloppyGeometries[] = {
	{1440, 2880, 80, 2, 18, 1, 224, 9, 0xF0, "1.44 MB"},
	{1200, 2400, 80, 2, 15, 1, 224, 7, 0xF9, "1.2 MB"},
	{ 720, 1440, 80, 2,  9, 2, 112, 3, 0xF9, "720 KB"},
	{ 360,  720, 40, 2,  9, 2, 112, 2, 0xFD, "360 KB"},
};

const Fat12Geometry *findFloppyGeometry(uint32_t sizeKb)
{
	for (const Fat12Geometry &g : kFloppyGeometries)
		if (g.sizeKb == sizeKb) return &g;
	return nullptr;
}

std::string_view trimAscii(std::string_view s)
{
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
		s.remove_prefix(1);
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
		s.remove_suffix(1);
	return s;
}

bool parseUnsigned(std::string_view s, uint32_t &out)
{
	s = trimAscii(s);
	if (s.empty()) return false;
	uint64_t val = 0;
	if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
	{
		s.remove_prefix(2);
		if (s.empty()) return false;
		for (char c : s)
		{
			uint32_t d = 0;
			if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
			else return false;
			val = (val << 4) | d;
			if (val > 0xFFFFFFFFull) return false;
		}
	}
	else
	{
		for (char c : s)
		{
			if (c < '0' || c > '9') return false;
			val = val * 10 + static_cast<uint32_t>(c - '0');
			if (val > 0xFFFFFFFFull) return false;
		}
	}
	out = static_cast<uint32_t>(val);
	return true;
}

int hexNibble(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

bool checkWriteInRange(const SectorWrite &w, const Fat12Geometry &g, std::string &error)
{
	if (w.cylinder >= g.cyls || w.head >= g.heads || w.sector == 0 || w.sector > g.spt ||
		w.bytes.size() > kSectorSize || w.offset > kSectorSize - w.bytes.size())
	{
		error = chimera::lang::tr("media.sector_write_range", {g.label,
			std::to_string(g.cyls - 1), std::to_string(g.heads - 1), std::to_string(g.spt)});
		return false;
	}
	return true;
}

/* 1980-01-01 00:00:00, which is also the earliest a FAT date field can say. */
constexpr uint16_t kFatDate = (0 << 9) | (1 << 5) | 1;
constexpr uint16_t kFatTime = 0;

struct Node
{
	std::string name;
	bool dir = false;
	uint64_t size = 0;
	std::string abs;
	std::vector<std::unique_ptr<Node>> kids;
	Node *parent = nullptr;

	std::string shortName; /* 11 bytes, name and extension, space padded */
	uint32_t firstCluster = 0;
	uint32_t clusters = 0;
};

Node *childDir(Node *parent, const std::string &name)
{
	for (auto &k : parent->kids)
		if (k->dir && k->name == name) return k.get();
	auto n = std::make_unique<Node>();
	n->name = name;
	n->dir = true;
	n->parent = parent;
	Node *raw = n.get();
	parent->kids.push_back(std::move(n));
	return raw;
}

/* NAME    EXT, 11 bytes, uppercase, in the character set the format allows. */
std::string shortNameOf(const std::string &in, bool dir)
{
	std::string base = in, ext;
	if (!dir)
	{
		const size_t dot = in.rfind('.');
		if (dot != std::string::npos && dot != 0)
		{
			base = in.substr(0, dot);
			ext = in.substr(dot + 1);
		}
	}
	auto clean = [](std::string s, size_t width) {
		std::string out;
		for (char c : s)
		{
			unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'a' && u <= 'z') u = static_cast<unsigned char>(u - 'a' + 'A');
			const bool ok = (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') ||
				std::strchr("$%'-_@~`!(){}^#&", static_cast<char>(u)) != nullptr;
			out.push_back(ok ? static_cast<char>(u) : '_');
			if (out.size() == width) break;
		}
		while (out.size() < width) out.push_back(' ');
		return out;
	};
	return clean(base, 8) + clean(ext, 3);
}

void put16(std::vector<uint8_t> &v, uint16_t x)
{
	v.push_back(static_cast<uint8_t>(x));
	v.push_back(static_cast<uint8_t>(x >> 8));
}

void put32(std::vector<uint8_t> &v, uint32_t x)
{
	for (int i = 0; i < 4; i++) v.push_back(static_cast<uint8_t>(x >> (i * 8)));
}

/* One 32-byte directory entry. */
void putEntry(std::vector<uint8_t> &v, const std::string &name11, bool dir, uint32_t firstCluster,
	uint32_t size)
{
	const size_t start = v.size();
	v.insert(v.end(), name11.begin(), name11.end());
	v.resize(start + 11, ' ');
	v.push_back(dir ? 0x10 : 0x20); /* attributes: directory, or archive */
	v.push_back(0);                 /* reserved */
	v.push_back(0);                 /* creation time, tenths */
	put16(v, kFatTime);
	put16(v, kFatDate);
	put16(v, kFatDate); /* last access */
	put16(v, 0);        /* high cluster word: always zero on FAT12 */
	put16(v, kFatTime);
	put16(v, kFatDate);
	put16(v, static_cast<uint16_t>(firstCluster));
	put32(v, size);
}

} // namespace

bool mediaParseSectorWrites(const std::string &spec, uint32_t sizeKb,
	std::vector<SectorWrite> &out, std::string &error)
{
	out.clear();
	const Fat12Geometry *geom = findFloppyGeometry(sizeKb);
	if (geom == nullptr)
	{
		error = chimera::lang::tr("media.floppy_bad_size", {std::to_string(sizeKb)});
		return false;
	}
	const std::string_view all = trimAscii(spec);
	if (all.empty()) return true;

	size_t pos = 0;
	while (pos <= all.size())
	{
		size_t semi = all.find(';', pos);
		if (semi == std::string_view::npos) semi = all.size();
		const std::string_view item = trimAscii(all.substr(pos, semi - pos));
		pos = semi + 1;
		if (item.empty()) continue;

		const size_t eq = item.find('=');
		if (eq == std::string_view::npos)
		{
			error = chimera::lang::tr("media.sector_write_syntax", {std::string(item)});
			return false;
		}
		const std::string_view lhs = trimAscii(item.substr(0, eq));
		const std::string_view rhs = trimAscii(item.substr(eq + 1));

		std::vector<std::string_view> parts;
		size_t p = 0;
		while (p <= lhs.size())
		{
			size_t colon = lhs.find(':', p);
			if (colon == std::string_view::npos) colon = lhs.size();
			parts.push_back(lhs.substr(p, colon - p));
			p = colon + 1;
		}
		if (parts.size() != 3 && parts.size() != 4)
		{
			error = chimera::lang::tr("media.sector_write_syntax", {std::string(item)});
			return false;
		}

		SectorWrite w;
		if (!parseUnsigned(parts[0], w.cylinder) || !parseUnsigned(parts[1], w.head) ||
			!parseUnsigned(parts[2], w.sector) || (parts.size() == 4 && !parseUnsigned(parts[3], w.offset)))
		{
			error = chimera::lang::tr("media.sector_write_syntax", {std::string(item)});
			return false;
		}

		if (rhs.empty() || (rhs.size() % 2) != 0)
		{
			error = chimera::lang::tr("media.sector_write_hex", {std::string(item)});
			return false;
		}
		w.bytes.reserve(rhs.size() / 2);
		for (size_t i = 0; i < rhs.size(); i += 2)
		{
			const int hi = hexNibble(rhs[i]), lo = hexNibble(rhs[i + 1]);
			if (hi < 0 || lo < 0)
			{
				error = chimera::lang::tr("media.sector_write_hex", {std::string(item)});
				return false;
			}
			w.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
		}

		if (!checkWriteInRange(w, *geom, error)) return false;
		out.push_back(std::move(w));
	}
	return true;
}

bool mediaWriteFat12(const std::vector<MediaEntry> &files, const std::string &outPath,
	const MediaProgress &progress, std::string &sha1Out, std::string &error,
	const FloppyOptions &options)
{
	const Fat12Geometry *geom = findFloppyGeometry(options.sizeKb);
	if (geom == nullptr)
	{
		error = chimera::lang::tr("media.floppy_bad_size", {std::to_string(options.sizeKb)});
		return false;
	}
	for (const SectorWrite &w : options.writes)
		if (!checkWriteInRange(w, *geom, error)) return false;

	const uint32_t rootSectors = geom->rootEntries * 32 / kSectorSize;
	const uint32_t firstDataSector = kReserved + kFatCount * geom->sectorsPerFat + rootSectors;
	const uint32_t clusterBytes = geom->spc * kSectorSize;
	const uint32_t clusterCount = (geom->totalSectors - firstDataSector) / geom->spc;

	/* ---- the tree ---- */
	Node root;
	root.dir = true;
	for (const auto &e : files)
	{
		Node *at = &root;
		size_t start = 0;
		for (;;)
		{
			const size_t slash = e.rel.find('/', start);
			if (slash == std::string::npos) break;
			at = childDir(at, e.rel.substr(start, slash - start));
			start = slash + 1;
		}
		/* an empty folder: made, with nothing in it */
		if (e.dir)
		{
			childDir(at, e.rel.substr(start));
			continue;
		}
		auto f = std::make_unique<Node>();
		f->name = e.rel.substr(start);
		f->size = e.size;
		f->abs = e.abs;
		f->parent = at;
		at->kids.push_back(std::move(f));
	}

	/* names and order, settled once */
	std::vector<Node *> dirs{ &root };
	std::vector<Node *> filesFlat;
	for (size_t i = 0; i < dirs.size(); i++)
	{
		Node *d = dirs[i];
		std::sort(d->kids.begin(), d->kids.end(),
			[](const std::unique_ptr<Node> &a, const std::unique_ptr<Node> &b) {
				if (a->dir != b->dir) return a->dir > b->dir;
				return a->name.compare(b->name) < 0;
			});
		std::map<std::string, int> seen;
		std::set<std::string> taken; /* every name given in this folder */
		/* every file's own short name first: a counter given to an earlier
		 * loser could be a later file's own name, and the folder then held two
		 * entries of one name (engine analysis, 2026-10-18) */
		std::set<std::string> natural;
		for (auto &k : d->kids)
		{
			k->shortName = shortNameOf(k->name, k->dir);
			natural.insert(k->shortName);
		}
		for (auto &k : d->kids)
		{
			if (int &n = seen[k->shortName]; ++n > 1)
			{
				/* ~1, ~2 ... taken from the sorted order, so the same folder
				 * always shortens the same way - and past any name already
				 * given, a file's own "NAME~2" among them */
				const std::string wanted = k->shortName;
				for (int c = n;; c++)
				{
					const std::string tail = "~" + std::to_string(c);
					std::string base = wanted.substr(0, 8);
					while (!base.empty() && base.back() == ' ') base.pop_back();
					if (base.size() + tail.size() > 8) base.resize(8 - tail.size());
					base += tail;
					base.resize(8, ' ');
					k->shortName = base + wanted.substr(8);
					if (taken.count(k->shortName) == 0 && natural.count(k->shortName) == 0) break;
				}
			}
			taken.insert(k->shortName);
			if (k->dir) dirs.push_back(k.get());
			else filesFlat.push_back(k.get());
		}
	}

	/* ---- does it fit ---- */
	if (root.kids.size() > geom->rootEntries)
	{
		error = chimera::lang::tr("media.root_too_full", {std::to_string(root.kids.size()), std::to_string(geom->rootEntries)});
		return false;
	}

	/* in 64 bits, and no file bigger than the disk: summed in 32, a file of
	 * terabytes wrapped round to a few clusters, passed, and its read then ran
	 * past the image buffer (engine analysis, 2026-10-18) */
	uint64_t needed = 0;
	for (Node *d : dirs)
	{
		if (d == &root) continue;
		/* "." and ".." come first in every subdirectory */
		const uint64_t bytes = (d->kids.size() + 2) * 32;
		d->clusters = static_cast<uint32_t>(std::min<uint64_t>((bytes + clusterBytes - 1) / clusterBytes, clusterCount + 1));
		needed += d->clusters;
	}
	for (Node *f : filesFlat)
	{
		const uint64_t clusters = (f->size + clusterBytes - 1) / clusterBytes;
		f->clusters = static_cast<uint32_t>(std::min<uint64_t>(clusters, clusterCount + 1));
		needed += clusters;
	}
	if (needed > clusterCount)
	{
		const uint64_t have = uint64_t(clusterCount) * clusterBytes;
		uint64_t want = 0;
		for (const auto &e : files) want += e.size;
		error = chimera::lang::tr("media.floppy_full", {geom->label, std::to_string(want), std::to_string(uint64_t(needed) * clusterBytes), std::to_string(have)});
		return false;
	}

	/* ---- addresses ---- */
	uint32_t next = 2; /* clusters 0 and 1 are not addressable */
	for (Node *d : dirs)
	{
		if (d == &root) continue;
		d->firstCluster = next;
		next += d->clusters;
	}
	for (Node *f : filesFlat)
	{
		f->firstCluster = f->size ? next : 0; /* an empty file owns no cluster */
		next += f->clusters;
	}

	/* ---- the image, built whole then written ----
	 * Floppy images are small enough to assemble in memory, and assembling it
	 * means every byte is set on purpose rather than left as whatever was there. */
	std::vector<uint8_t> img(size_t(geom->totalSectors) * kSectorSize, 0);

	{
		std::vector<uint8_t> boot;
		boot.push_back(0xEB); boot.push_back(0x3C); boot.push_back(0x90); /* jmp, nop */
		const char *oem = "CHIMERA ";
		boot.insert(boot.end(), oem, oem + 8);
		put16(boot, kSectorSize);
		boot.push_back(static_cast<uint8_t>(geom->spc));
		put16(boot, kReserved);
		boot.push_back(kFatCount);
		put16(boot, static_cast<uint16_t>(geom->rootEntries));
		put16(boot, static_cast<uint16_t>(geom->totalSectors));
		boot.push_back(geom->media);
		put16(boot, static_cast<uint16_t>(geom->sectorsPerFat));
		put16(boot, static_cast<uint16_t>(geom->spt));
		put16(boot, static_cast<uint16_t>(geom->heads));
		put32(boot, 0);                 /* hidden sectors */
		put32(boot, 0);                 /* large sector count */
		boot.push_back(0);              /* drive number */
		boot.push_back(0);              /* reserved */
		boot.push_back(0x29);           /* extended boot signature */
		/* The volume serial number is where DOS wrote the moment of formatting.
		 * Fixed here, or two identical disks would not hash alike. */
		put32(boot, 0x00000000);
		const char *label = "CHIMERA    ";
		boot.insert(boot.end(), label, label + 11);
		const char *fsType = "FAT12   ";
		boot.insert(boot.end(), fsType, fsType + 8);
		/* What a machine runs when it boots from this floppy (user-decided,
		 * 2026-10-15): it says the disk holds no system, waits for a key and
		 * starts the boot again, as a DOS data floppy does, so the person can
		 * take it out. It used to be zeros, which the CPU ran into whatever
		 * followed. Our own code, loaded at 0000:7C00:
		 *   cli; xor ax,ax; mov ds,ax; mov ss,ax; mov sp,7C00h; sti
		 *   mov si,7C62h
		 *   next: lodsb; or al,al; jz key; mov ah,0Eh; mov bx,7; int 10h; jmp next
		 *   key:  xor ax,ax; int 16h; int 19h; jmp $
		 * and the message after it, at 7C62h. */
		static const uint8_t kBootCode[] = {
			0xFA, 0x31, 0xC0, 0x8E, 0xD8, 0x8E, 0xD0, 0xBC, 0x00, 0x7C, 0xFB,
			0xBE, 0x62, 0x7C,
			0xAC, 0x08, 0xC0, 0x74, 0x09, 0xB4, 0x0E, 0xBB, 0x07, 0x00, 0xCD, 0x10, 0xEB, 0xF2,
			0x31, 0xC0, 0xCD, 0x16, 0xCD, 0x19, 0xEB, 0xFE,
		};
		static const char kBootMessage[] =
			"\r\nThis floppy holds files, not a system to start.\r\n"
			"Take it out and press a key to start again.\r\n";
		static_assert(0x3E + sizeof kBootCode == 0x62, "the message's address is in the code");
		boot.insert(boot.end(), kBootCode, kBootCode + sizeof kBootCode);
		boot.insert(boot.end(), kBootMessage, kBootMessage + sizeof kBootMessage); /* with its 0 */
		boot.resize(510, 0);
		boot.push_back(0x55);
		boot.push_back(0xAA);
		std::memcpy(img.data(), boot.data(), boot.size());
	}

	/* ---- the allocation table ---- */
	std::vector<uint16_t> fat(clusterCount + 2, 0);
	fat[0] = static_cast<uint16_t>(0xF00u | geom->media);
	fat[1] = 0xFFF;
	auto chain = [&](uint32_t first, uint32_t count) {
		for (uint32_t i = 0; i < count; i++)
			fat[first + i] = (i + 1 == count) ? 0xFFF : static_cast<uint16_t>(first + i + 1);
	};
	for (Node *d : dirs)
		if (d != &root) chain(d->firstCluster, d->clusters);
	for (Node *f : filesFlat)
		if (f->size) chain(f->firstCluster, f->clusters);

	{
		std::vector<uint8_t> packed(geom->sectorsPerFat * kSectorSize, 0);
		/* Entries are packed in pairs, and a 1.44 MB disk has an odd number of
		 * them (2849): the last, the disk's last cluster, went unwritten and
		 * read as free - a file that filled the disk lost its end of chain. */
		if (fat.size() % 2 != 0) fat.push_back(0);
		for (size_t i = 0; i + 1 < fat.size(); i += 2)
		{
			const uint32_t a = fat[i], b = fat[i + 1];
			const size_t at = (i * 3) / 2;
			if (at + 2 >= packed.size()) break;
			packed[at] = static_cast<uint8_t>(a & 0xFF);
			packed[at + 1] = static_cast<uint8_t>(((a >> 8) & 0x0F) | ((b & 0x0F) << 4));
			packed[at + 2] = static_cast<uint8_t>((b >> 4) & 0xFF);
		}
		for (uint32_t c = 0; c < kFatCount; c++)
			std::memcpy(img.data() + size_t(kReserved + c * geom->sectorsPerFat) * kSectorSize,
				packed.data(), packed.size());
	}

	auto clusterAt = [&](uint32_t cluster) {
		return img.data() + size_t(firstDataSector + (cluster - 2) * geom->spc) * kSectorSize;
	};

	/* ---- directories ---- */
	{
		std::vector<uint8_t> rootDir;
		for (const auto &k : root.kids)
			putEntry(rootDir, k->shortName, k->dir, k->firstCluster,
				k->dir ? 0 : static_cast<uint32_t>(k->size));
		rootDir.resize(size_t(rootSectors) * kSectorSize, 0);
		std::memcpy(img.data() + size_t(kReserved + kFatCount * geom->sectorsPerFat) * kSectorSize,
			rootDir.data(), rootDir.size());
	}
	for (Node *d : dirs)
	{
		if (d == &root) continue;
		std::vector<uint8_t> v;
		putEntry(v, ".          ", true, d->firstCluster, 0);
		putEntry(v, "..         ", true, d->parent == &root ? 0 : d->parent->firstCluster, 0);
		for (const auto &k : d->kids)
			putEntry(v, k->shortName, k->dir, k->firstCluster,
				k->dir ? 0 : static_cast<uint32_t>(k->size));
		v.resize(size_t(d->clusters) * clusterBytes, 0);
		std::memcpy(clusterAt(d->firstCluster), v.data(), v.size());
	}

	/* ---- file data ---- */
	uint64_t bytesTotal = 0;
	for (const auto &e : files) bytesTotal += e.size;
	uint64_t bytesDone = 0;
	for (size_t i = 0; i < filesFlat.size(); i++)
	{
		Node *f = filesFlat[i];
		if (f->size == 0) continue;
		std::FILE *in = chimera::openFile(f->abs.c_str(), "rb");
		if (!in)
		{
			error = chimera::lang::tr("new_project.cannot_read", {f->name});
			return false;
		}
		const size_t got = std::fread(clusterAt(f->firstCluster), 1, static_cast<size_t>(f->size), in);
		std::fclose(in);
		if (got != f->size)
		{
			error = chimera::lang::tr("media.changed_while_packed", {f->name});
			return false;
		}
		bytesDone += got;
		if (progress && !progress(f->name.c_str(), bytesDone, bytesTotal, i + 1, filesFlat.size()))
		{
			error = "cancelled";
			return false;
		}
	}

	/* ---- raw sector writes (copy-protection key sectors, etc.) ---- */
	for (const SectorWrite &w : options.writes)
	{
		const size_t lba = (size_t(w.cylinder) * geom->heads + w.head) * geom->spt + (w.sector - 1);
		std::memcpy(img.data() + lba * kSectorSize + w.offset, w.bytes.data(), w.bytes.size());
	}

	/* under a name of its own, moved over the image when all of it is on the
	 * disk: see OutFile in media_maker.cpp */
	chimera::FileWriter writer;
	if (!writer.open(outPath.c_str()))
	{
		error = chimera::lang::tr("engine.could_not_create", {outPath});
		return false;
	}
	if (!writer.write(img.data(), img.size()) || !writer.commit())
	{
		error = chimera::lang::tr("media.disk_full");
		return false;
	}

	Sha1Stream sha;
	sha.update(img.data(), img.size());
	sha1Out = sha.finishHex();
	return true;
}

} // namespace chimera
