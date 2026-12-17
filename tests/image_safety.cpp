//Regression tests for the image loaders in shared/Renderer (SoftSurface's BMP
//and RTTEX readers, JPGSurfaceLoader, and the checks in ImageSafety.h): files
//whose headers don't match their contents must be refused, or loaded without
//reading or writing outside their buffers, and well formed ones must still
//decode to the right pixels.
//
//Builds without the engine (tests/image_stubs stands in for it, shared/ is only
//needed behind it for jpeglib and the file format headers).  From the repo root:
//
//  (Windows, VS dev prompt; one line, with JPG standing for shared/Irrlicht/source/Irrlicht/jpeglib)
//  cl /nologo /EHsc /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I tests/image_stubs /I shared tests/image_safety.cpp JPG/*.c /Fe:tests/output/image_safety.exe
//
//  (Linux, Mac)
//  gcc -c -w shared/Irrlicht/source/Irrlicht/jpeglib/*.c
//  g++ -std=c++11 -Wall -I tests/image_stubs -I shared tests/image_safety.cpp *.o -o image_safety
//
//Leave NDEBUG out: an assert in a loader that depends on what a file holds stops a Debug build of an app on a
//bad file, and without NDEBUG it stops this test too.
//
//Run it with no arguments.  Exit code 0 = all passed.  Every file is handed to
//the loader in a buffer that ends right before a page that can't be touched, so
//a read past the end of the file stops the test on the spot.
//
//"image_safety --hash" is a tool for comparing two builds of the loaders on real
//files: it reads records from stdin (4 bytes length, 4 bytes checkerboard flag,
//then the file) and prints one line for each with the decoded size and a hash of
//the pixels.  "--count", "--load N" and "--blit" run one piece of the test at a
//time, for trying an older build of the loaders that may not survive a case.

#include "PlatformPrecomp.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#undef LoadImage
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#define RT_JPG_SUPPORT
#include "Renderer/ImageSafety.h"
#include "Renderer/SoftSurface.cpp"
#include "Renderer/JPGSurfaceLoader.cpp"

static int g_checks = 0;
static int g_failures = 0;
static string g_currentCase;

//"--load N" runs only the Nth file load, for trying one file at a time against a build that may not survive it
static int g_onlyLoad = -1;
static int g_loadCount = 0;

static void Check(bool bOK, const string &what)
{
	if (g_onlyLoad != -1) return; //not checking anything, only loading
	g_checks++;
	if (bOK) return;
	g_failures++;
	printf("FAIL [%s] %s\n", g_currentCase.c_str(), what.c_str());
}

//------------------------------------------------------------------ guarded input

//A copy of a file placed so that its last byte is the last byte of a page, with the page after it made
//inaccessible: reading one byte past the file faults.
class GuardedBuffer
{
public:
	GuardedBuffer(const vector<uint8> &data) : m_pBase(NULL), m_pData(NULL), m_total(0)
	{
		const size_t page = PageSize();
		const size_t dataPages = (data.size() + page - 1) / page + 1; //at least one, so an empty file has an address too
		m_total = (dataPages + 1) * page;

#ifdef _WIN32
		m_pBase = (uint8*)VirtualAlloc(NULL, m_total, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		if (!m_pBase) { printf("VirtualAlloc failed\n"); exit(2); }
		DWORD old;
		VirtualProtect(m_pBase + dataPages * page, page, PAGE_NOACCESS, &old);
#else
		m_pBase = (uint8*)mmap(NULL, m_total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (m_pBase == (uint8*)MAP_FAILED) { printf("mmap failed\n"); exit(2); }
		mprotect(m_pBase + dataPages * page, page, PROT_NONE);
#endif
		m_pData = m_pBase + dataPages * page - data.size();
		if (!data.empty()) memcpy(m_pData, &data[0], data.size());
	}

	~GuardedBuffer()
	{
#ifdef _WIN32
		VirtualFree(m_pBase, 0, MEM_RELEASE);
#else
		munmap(m_pBase, m_total);
#endif
	}

	uint8 * Get() { return m_pData; }

private:
	static size_t PageSize()
	{
#ifdef _WIN32
		SYSTEM_INFO info;
		GetSystemInfo(&info);
		return info.dwPageSize;
#else
		return (size_t)sysconf(_SC_PAGESIZE);
#endif
	}

	uint8 *m_pBase;
	uint8 *m_pData;
	size_t m_total;
};

static bool LoadImageFile(SoftSurface &s, const vector<uint8> &file, bool bChecker)
{
	if (g_onlyLoad != -1 && g_loadCount++ != g_onlyLoad) return false;
	if (g_onlyLoad >= 0)
	{
		printf("%s\n", g_currentCase.c_str());
		fflush(stdout);
	}

	GuardedBuffer buffer(file);
	return s.LoadFileFromMemory(buffer.Get(), SoftSurface::COLOR_KEY_NONE, (int)file.size(), false, bChecker);
}

//------------------------------------------------------------------ builders

static void Put16(vector<uint8> &v, size_t pos, uint32 value)
{
	v[pos] = uint8(value); v[pos + 1] = uint8(value >> 8);
}

static void Put32(vector<uint8> &v, size_t pos, uint32 value)
{
	v[pos] = uint8(value); v[pos + 1] = uint8(value >> 8); v[pos + 2] = uint8(value >> 16); v[pos + 3] = uint8(value >> 24);
}

struct BMPSpec
{
	BMPSpec() : width(2), height(2), bitCount(24), compression(0), colorsUsed(0), headerSize(40), paletteEntries(0),
		pixelOffset(-1) {}

	int width, height; //as written to the header, so negative is allowed
	int bitCount;
	uint32 compression;
	uint32 colorsUsed;
	uint32 headerSize;
	int paletteEntries; //how many 4 byte entries are really in the file
	int pixelOffset; //-1: right behind the palette
	vector<uint8> pixels; //written as given
};

static vector<uint8> MakeBMP(const BMPSpec &spec)
{
	const size_t paletteStart = 14 + 40;
	const size_t pixelStart = paletteStart + (size_t)spec.paletteEntries * 4;

	vector<uint8> v(pixelStart, 0);
	v[0] = 'B'; v[1] = 'M';
	Put32(v, 2, (uint32)(pixelStart + spec.pixels.size()));
	Put32(v, 10, spec.pixelOffset >= 0 ? (uint32)spec.pixelOffset : (uint32)pixelStart);
	Put32(v, 14, spec.headerSize);
	Put32(v, 18, (uint32)spec.width);
	Put32(v, 22, (uint32)spec.height);
	Put16(v, 26, 1);
	Put16(v, 28, (uint32)spec.bitCount);
	Put32(v, 30, spec.compression);
	Put32(v, 46, spec.colorsUsed);

	for (int i = 0; i < spec.paletteEntries; i++)
	{
		//BGRX, a different color for each entry
		v[paletteStart + i * 4 + 0] = uint8(i);
		v[paletteStart + i * 4 + 1] = uint8(255 - i);
		v[paletteStart + i * 4 + 2] = uint8(i * 7);
	}

	v.insert(v.end(), spec.pixels.begin(), spec.pixels.end());
	return v;
}

static vector<uint8> MakeRTTEX(int width, int height, int format, bool bUsesAlpha, int dataSize, const vector<uint8> &data)
{
	rttex_header header;
	memset(&header, 0, sizeof(header));
	memcpy(header.rtFileHeader.fileTypeID, C_RTFILE_TEXTURE_HEADER, 6);
	header.width = width;
	header.height = height;
	header.originalWidth = width;
	header.originalHeight = height;
	header.format = format;
	header.bUsesAlpha = bUsesAlpha ? 1 : 0;
	header.mipmapCount = 1;

	rttex_mip_header mip;
	memset(&mip, 0, sizeof(mip));
	mip.width = width;
	mip.height = height;
	mip.dataSize = dataSize;

	vector<uint8> v(sizeof(header) + sizeof(mip));
	memcpy(&v[0], &header, sizeof(header));
	memcpy(&v[sizeof(header)], &mip, sizeof(mip));
	v.insert(v.end(), data.begin(), data.end());
	return v;
}

//jpeglib writing into a vector
struct MemoryDestination
{
	jpeg_destination_mgr pub;
	vector<uint8> *pOut;
	JOCTET buffer[4096];
};

static void MemDestInit(j_compress_ptr cinfo)
{
	MemoryDestination *pDest = (MemoryDestination*)cinfo->dest;
	pDest->pub.next_output_byte = pDest->buffer;
	pDest->pub.free_in_buffer = sizeof(pDest->buffer);
}

static boolean MemDestEmpty(j_compress_ptr cinfo)
{
	MemoryDestination *pDest = (MemoryDestination*)cinfo->dest;
	pDest->pOut->insert(pDest->pOut->end(), pDest->buffer, pDest->buffer + sizeof(pDest->buffer));
	pDest->pub.next_output_byte = pDest->buffer;
	pDest->pub.free_in_buffer = sizeof(pDest->buffer);
	return TRUE;
}

static void MemDestTerm(j_compress_ptr cinfo)
{
	MemoryDestination *pDest = (MemoryDestination*)cinfo->dest;
	pDest->pOut->insert(pDest->pOut->end(), pDest->buffer, pDest->buffer + (sizeof(pDest->buffer) - pDest->pub.free_in_buffer));
}

//a width by height JPEG, left half dark and right half bright
static vector<uint8> MakeJPG(int width, int height)
{
	vector<uint8> out;

	jpeg_compress_struct cinfo;
	jpeg_error_mgr jerr;
	cinfo.err = jpeg_std_error(&jerr);
	jpeg_create_compress(&cinfo);

	MemoryDestination dest;
	dest.pOut = &out;
	dest.pub.init_destination = MemDestInit;
	dest.pub.empty_output_buffer = MemDestEmpty;
	dest.pub.term_destination = MemDestTerm;
	cinfo.dest = &dest.pub;

	cinfo.image_width = width;
	cinfo.image_height = height;
	cinfo.input_components = 3;
	cinfo.in_color_space = JCS_RGB;
	jpeg_set_defaults(&cinfo);
	jpeg_set_quality(&cinfo, 90, TRUE);
	jpeg_start_compress(&cinfo, TRUE);

	vector<uint8> row((size_t)width * 3);
	for (int x = 0; x < width; x++)
	{
		const uint8 c = x < width / 2 ? 20 : 230;
		row[x * 3] = c; row[x * 3 + 1] = c; row[x * 3 + 2] = c;
	}

	JSAMPROW pRow = &row[0];
	while (cinfo.next_scanline < cinfo.image_height) jpeg_write_scanlines(&cinfo, &pRow, 1);

	jpeg_finish_compress(&cinfo);
	jpeg_destroy_compress(&cinfo);
	return out;
}

//------------------------------------------------------------------ BMP tests

static void ExpectRefused(const string &name, const vector<uint8> &file)
{
	for (int checker = 0; checker < 2; checker++)
	{
		g_currentCase = name + (checker ? " (checkerboard loader)" : " (plain loader)");
		SoftSurface s;
		const bool bLoaded = LoadImageFile(s, file, checker == 1);
		if (g_onlyLoad != -1) continue;
		Check(!bLoaded, "should have been refused");
		Check(s.GetPixelData() == NULL, "nothing should stay allocated");
	}
}

//a file that stops before its last rows: it loads (old DMODs have such files), and nothing past its end is read
static void ExpectCutShortLoads(const string &name, const vector<uint8> &file, int width, int height)
{
	for (int checker = 0; checker < 2; checker++)
	{
		g_currentCase = name + (checker ? " (checkerboard loader)" : " (plain loader)");
		SoftSurface s;
		const bool bLoaded = LoadImageFile(s, file, checker == 1);
		if (g_onlyLoad != -1) continue;
		Check(bLoaded && s.GetPixelData() != NULL, "should load");
		Check(s.GetWidth() == width && s.GetHeight() == height, "size");
	}
}

static void TestBMP()
{
	//---- well formed files still load
	{
		BMPSpec spec;
		spec.bitCount = 24;
		const uint8 pixels[] = { 0,0,255, 0,255,0, 0,0, 255,0,0, 255,255,255, 0,0 }; //bottom row first, rows padded to 4
		spec.pixels.assign(pixels, pixels + sizeof(pixels));

		for (int checker = 0; checker < 2; checker++)
		{
			g_currentCase = checker ? "24 bit (checkerboard loader)" : "24 bit (plain loader)";
			SoftSurface s;
			Check(LoadImageFile(s, MakeBMP(spec), checker == 1), "should load");
			Check(s.GetWidth() == 2 && s.GetHeight() == 2, "size");
			if (s.GetPixelData())
			{
				//the loaders flip the rows: the file's last row (the top of the picture) comes first
				glColorBytes c = s.GetPixel(0, 0);
				Check(c.r == 0 && c.g == 0 && c.b == 255, "top left should be blue");
				c = s.GetPixel(1, 1);
				Check(c.r == 0 && c.g == 255 && c.b == 0, "bottom right should be green");
			}
		}
	}

	{
		BMPSpec spec;
		spec.bitCount = 8;
		spec.paletteEntries = 256;
		const uint8 pixels[] = { 1,2,0,0, 3,4,0,0 };
		spec.pixels.assign(pixels, pixels + sizeof(pixels));

		for (int checker = 0; checker < 2; checker++)
		{
			g_currentCase = checker ? "8 bit (checkerboard loader)" : "8 bit (plain loader)";
			SoftSurface s;
			Check(LoadImageFile(s, MakeBMP(spec), checker == 1), "should load");
			Check(s.GetWidth() == 2 && s.GetHeight() == 2, "size");
			Check(s.GetPaletteColorCount() == 256, "palette size");
			if (s.GetPixelData())
			{
				glColorBytes c = s.GetPixel(0, 0); //file's last row, first pixel: index 3
				Check(c.r == 21 && c.g == 252 && c.b == 3, "top left should be palette entry 3");
			}
		}
	}

	//---- a palette count bigger than the palette
	{
		BMPSpec spec;
		spec.bitCount = 8;
		spec.paletteEntries = 256;
		spec.colorsUsed = 100000;
		const uint8 pixels[] = { 1,2,0,0, 3,4,0,0 };
		spec.pixels.assign(pixels, pixels + sizeof(pixels));

		//pad the file so 100000 entries really could be read from it: what protects the palette is its own size
		vector<uint8> file = MakeBMP(spec);
		file.resize(file.size() + 400000, 0x41);

		for (int checker = 0; checker < 2; checker++)
		{
			g_currentCase = checker ? "palette count 100000 (checkerboard loader)" : "palette count 100000 (plain loader)";
			SoftSurface s;
			Check(LoadImageFile(s, file, checker == 1), "should load, with the count cut down");
			Check(s.GetPaletteColorCount() == 256, "palette size should be 256");
			Check(s.GetWidth() == 2 && s.GetHeight() == 2, "size");
			Check(s.GetSurfaceType() == (checker ? SoftSurface::SURFACE_RGBA : SoftSurface::SURFACE_PALETTE_8BIT), "surface type should be untouched");
		}

		spec.colorsUsed = 0xFFFFFFFFu;
		for (int checker = 0; checker < 2; checker++)
		{
			g_currentCase = checker ? "palette count 4 billion (checkerboard loader)" : "palette count 4 billion (plain loader)";
			SoftSurface s;
			Check(LoadImageFile(s, MakeBMP(spec), checker == 1), "should load, with the count cut down");
			Check(s.GetPaletteColorCount() == 256, "palette size should be 256");
		}

		spec.colorsUsed = 0;
		spec.paletteEntries = 4;
		ExpectRefused("8 bit with a 4 entry palette and no count", MakeBMP(spec));

		spec.bitCount = 1;
		spec.colorsUsed = 5000;
		spec.paletteEntries = 2;
		ExpectRefused("1 bit, palette count 5000, 2 in the file", MakeBMP(spec));
	}

	//---- sizes that don't fit
	{
		BMPSpec spec;
		spec.bitCount = 32;
		spec.pixels.assign(64, 0x55);

		spec.width = 65536; spec.height = 65537;
		ExpectRefused("65536 by 65537", MakeBMP(spec));

		spec.width = 0x40000001; spec.height = 4;
		ExpectRefused("width 0x40000001", MakeBMP(spec));

		spec.width = -2; spec.height = 2;
		ExpectRefused("negative width", MakeBMP(spec));

		spec.width = 2; spec.height = (int)0x80000000;
		ExpectRefused("height that can't be negated", MakeBMP(spec));

		spec.width = 0; spec.height = 2;
		ExpectRefused("zero width", MakeBMP(spec));

		spec.width = 2; spec.height = 0;
		ExpectRefused("zero height", MakeBMP(spec));

		spec.width = 40000; spec.height = 40000;
		spec.bitCount = 1;
		spec.paletteEntries = 2;
		ExpectRefused("40000 by 40000 at 1 bit", MakeBMP(spec));
	}

	//---- pixel data that isn't all there
	{
		const int depths[] = { 1, 8, 16, 24, 32 };
		for (int i = 0; i < 5; i++)
		{
			BMPSpec spec;
			spec.bitCount = depths[i];
			spec.width = 64; spec.height = 64;
			if (depths[i] <= 8) spec.paletteEntries = depths[i] == 1 ? 2 : 256;
			spec.pixels.assign(10, 0x33);
			ExpectCutShortLoads("64 by 64 at " + to_string(depths[i]) + " bit with 10 bytes of pixels", MakeBMP(spec), 64, 64);

			spec.height = -64;
			ExpectCutShortLoads("top-down 64 by 64 at " + to_string(depths[i]) + " bit with 10 bytes of pixels", MakeBMP(spec), 64, 64);
		}

		BMPSpec spec;
		spec.pixels.assign(16, 0);
		spec.pixelOffset = 60000;
		ExpectRefused("pixel offset past the end", MakeBMP(spec));

		//one byte short of two padded rows
		spec.pixelOffset = -1;
		spec.pixels.assign(15, 0);
		ExpectCutShortLoads("one byte short", MakeBMP(spec), 2, 2);

		//a header and not one byte of pixels
		spec.pixels.clear();
		ExpectRefused("no pixel data at all", MakeBMP(spec));

		//the bottom row is there, the top row isn't: what's there shows, the rest is black
		{
			BMPSpec half;
			half.bitCount = 24;
			const uint8 pixels[] = { 0,0,255, 0,255,0, 0,0 }; //red, green and the row's padding
			half.pixels.assign(pixels, pixels + sizeof(pixels));

			for (int checker = 0; checker < 2; checker++)
			{
				g_currentCase = checker ? "top row missing (checkerboard loader)" : "top row missing (plain loader)";
				SoftSurface s;
				const bool bLoaded = LoadImageFile(s, MakeBMP(half), checker == 1);
				if (g_onlyLoad != -1) continue;
				Check(bLoaded && s.GetPixelData() && s.GetWidth() == 2 && s.GetHeight() == 2, "should load");
				if (bLoaded && s.GetPixelData())
				{
					glColorBytes c = s.GetPixel(0, 1);
					Check(c.r == 255 && c.g == 0 && c.b == 0, "bottom left should be red");
					c = s.GetPixel(1, 1);
					Check(c.r == 0 && c.g == 255 && c.b == 0, "bottom right should be green");
					c = s.GetPixel(0, 0);
					Check(c.r == 0 && c.g == 0 && c.b == 0, "top left should be black");
					c = s.GetPixel(1, 0);
					Check(c.r == 0 && c.g == 0 && c.b == 0, "top right should be black");
				}
			}
		}
	}

	//---- headers that aren't all there
	{
		vector<uint8> file;
		file.push_back('B'); file.push_back('M');
		ExpectRefused("2 byte file", file);
		file.resize(10, 0);
		ExpectRefused("10 byte file", file);
		file.resize(53, 0);
		ExpectRefused("53 byte file", file);

		BMPSpec spec;
		spec.bitCount = 32;
		spec.compression = 3; //BI_BITFIELDS, whose masks sit behind the 40 bytes
		spec.width = 1; spec.height = 1;
		spec.pixelOffset = 54;
		spec.pixels.assign(4, 0xFF);
		ExpectRefused("bitfields with the masks cut off", MakeBMP(spec));

		spec.compression = 2; //RLE4
		ExpectRefused("RLE4", MakeBMP(spec));
		spec.compression = 0;
		spec.bitCount = 64;
		ExpectRefused("64 bit", MakeBMP(spec));
	}

	//---- RLE8 streams that point outside the image, or never end
	{
		BMPSpec spec;
		spec.bitCount = 8;
		spec.compression = 1;
		spec.paletteEntries = 256;
		spec.width = 4; spec.height = 4;

		struct RLECase { const char *pName; vector<uint8> stream; };
		vector<RLECase> cases;

		{
			RLECase c; c.pName = "RLE: thousands of line ends, then pixels";
			for (int i = 0; i < 5000; i++) { c.stream.push_back(0); c.stream.push_back(0); }
			for (int i = 0; i < 500; i++) { c.stream.push_back(255); c.stream.push_back(7); }
			c.stream.push_back(0); c.stream.push_back(1);
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: no end marker";
			for (int i = 0; i < 3000; i++) { c.stream.push_back(200); c.stream.push_back(9); c.stream.push_back(0); c.stream.push_back(0); }
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: jumps";
			for (int i = 0; i < 3000; i++) { c.stream.push_back(0); c.stream.push_back(2); c.stream.push_back(255); c.stream.push_back(255); c.stream.push_back(3); c.stream.push_back(5); }
			c.stream.push_back(0); c.stream.push_back(1);
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: literal run longer than the file";
			c.stream.push_back(0); c.stream.push_back(250); c.stream.push_back(1); c.stream.push_back(2);
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: literal runs past the last row";
			for (int i = 0; i < 4; i++) { c.stream.push_back(0); c.stream.push_back(0); }
			for (int i = 0; i < 200; i++)
			{
				c.stream.push_back(0); c.stream.push_back(254);
				for (int j = 0; j < 254; j++) c.stream.push_back(uint8(j));
			}
			c.stream.push_back(0); c.stream.push_back(1);
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: one byte";
			c.stream.push_back(5);
			cases.push_back(c);
		}
		{
			RLECase c; c.pName = "RLE: jump cut off";
			c.stream.push_back(0); c.stream.push_back(2); c.stream.push_back(9);
			cases.push_back(c);
		}

		for (size_t i = 0; i < cases.size(); i++)
		{
			spec.pixels = cases[i].stream;
			for (int checker = 0; checker < 2; checker++)
			{
				g_currentCase = string(cases[i].pName) + (checker ? " (checkerboard loader)" : " (plain loader)");
				SoftSurface s;
				Check(LoadImageFile(s, MakeBMP(spec), checker == 1), "should load what it can");
				Check(s.GetWidth() == 4 && s.GetHeight() == 4, "size");
			}
		}

		//a real little RLE image: two rows of "3 of color 1, 1 of color 2", then the end
		const uint8 good[] = { 3,1, 1,2, 0,0, 3,1, 1,2, 0,0, 0,1 };
		spec.width = 4; spec.height = 2;
		spec.pixels.assign(good, good + sizeof(good));
		g_currentCase = "RLE: well formed (checkerboard loader)";
		SoftSurface s;
		Check(LoadImageFile(s, MakeBMP(spec), true), "should load");
		if (s.GetPixelData())
		{
			glColorBytes c = s.GetPixel(0, 0);
			Check(c.r == 7 && c.g == 254 && c.b == 1, "first pixel should be palette entry 1");
			c = s.GetPixel(3, 1);
			Check(c.r == 14 && c.g == 253 && c.b == 2, "last pixel should be palette entry 2");
		}
	}
}

//------------------------------------------------------------------ RTTEX tests

#define GL_UNSIGNED_BYTE_FORMAT 0x1401

static void TestRTTEX()
{
	vector<uint8> pixels;
	for (int i = 0; i < 16; i++) pixels.push_back(uint8(10 + i));

	{
		g_currentCase = "rttex: well formed 2 by 2";
		SoftSurface s;
		Check(LoadImageFile(s, MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 16, pixels), false), "should load");
		Check(s.GetWidth() == 2 && s.GetHeight() == 2, "size");
		Check(s.GetSurfaceType() == SoftSurface::SURFACE_RGBA, "type");
	}

	{
		//more data in the file than the image holds: the image's size wins
		vector<uint8> big(100000, 0x77);
		g_currentCase = "rttex: data size bigger than the image";
		SoftSurface s;
		Check(LoadImageFile(s, MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 100000, big), false), "should load");
		Check(s.GetWidth() == 2 && s.GetHeight() == 2, "size");
	}

	{
		//less data than the image holds: what's missing reads as zero
		g_currentCase = "rttex: data size smaller than the image";
		SoftSurface s;
		Check(LoadImageFile(s, MakeRTTEX(4, 4, GL_UNSIGNED_BYTE_FORMAT, false, 16, pixels), false), "should load");
		if (s.GetPixelData()) Check(s.GetPixelData()[4 * 4 * 3 - 1] == 0, "the missing part should be zero");
	}

	ExpectRefused("rttex: data size past the end of the file", MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 1000000, pixels));
	ExpectRefused("rttex: negative data size", MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, -16, pixels));
	ExpectRefused("rttex: 65536 by 65536", MakeRTTEX(65536, 65536, GL_UNSIGNED_BYTE_FORMAT, true, 16, pixels));
	ExpectRefused("rttex: negative width", MakeRTTEX(-2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 16, pixels));

	{
		vector<uint8> file = MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 16, pixels);
		file.resize(60);
		ExpectRefused("rttex: header cut off", file);
	}

	{
		//an rttex holding an rttex holding an rttex...
		vector<uint8> inner = MakeRTTEX(2, 2, GL_UNSIGNED_BYTE_FORMAT, true, 16, pixels);
		for (int i = 0; i < 3; i++) inner = MakeRTTEX(2, 2, RT_FORMAT_EMBEDDED_FILE, true, (int)inner.size(), inner);
		ExpectRefused("rttex: nested", inner);

		vector<uint8> tiny(3, 0xFF);
		ExpectRefused("rttex: 3 byte embedded file", MakeRTTEX(2, 2, RT_FORMAT_EMBEDDED_FILE, true, 3, tiny));
	}

	{
		g_currentCase = "rttex: holding a jpg";
		vector<uint8> jpg = MakeJPG(16, 8);
		SoftSurface s;
		Check(LoadImageFile(s, MakeRTTEX(16, 8, RT_FORMAT_EMBEDDED_FILE, false, (int)jpg.size(), jpg), false), "should load");
		Check(s.GetWidth() == 16 && s.GetHeight() == 8, "size");
	}
}

//------------------------------------------------------------------ JPG tests

static void TestJPG()
{
	{
		g_currentCase = "jpg: well formed 32 by 16";
		SoftSurface s;
		Check(LoadImageFile(s, MakeJPG(32, 16), false), "should load");
		Check(s.GetWidth() == 32 && s.GetHeight() == 16, "size");
		if (s.GetPixelData())
		{
			Check(s.GetPixel(2, 8).r < 60, "left side should be dark");
			Check(s.GetPixel(29, 8).r > 190, "right side should be bright");
		}
	}

	{
		//wider than 21845 pixels: three bytes a pixel no longer fit in 16 bits
		g_currentCase = "jpg: 30000 pixels wide";
		SoftSurface s;
		Check(LoadImageFile(s, MakeJPG(30000, 3), false), "should load");
		Check(s.GetWidth() == 30000 && s.GetHeight() == 3, "size");
		if (s.GetPixelData())
		{
			Check(s.GetPixel(100, 1).r < 60, "left side should be dark");
			Check(s.GetPixel(29900, 1).r > 190, "right side should be bright");
			Check(s.GetPixel(29900, 2).r > 190, "right side of the last row should be bright");
		}
	}

	{
		//cut off at every length: no read past the end, whatever the decoder makes of it
		vector<uint8> whole = MakeJPG(48, 48);
		g_currentCase = "jpg: cut short";
		int loaded = 0;
		for (size_t length = 8; length < whole.size(); length += 3)
		{
			vector<uint8> part(whole.begin(), whole.begin() + length);
			SoftSurface s;
			if (LoadImageFile(s, part, false)) loaded++;
		}
		Check(loaded > 0, "a jpg missing only its tail should still load");
	}

	{
		//a marker that says it's much longer than the file
		g_currentCase = "jpg: marker longer than the file";
		vector<uint8> whole = MakeJPG(16, 16);
		vector<uint8> file;
		file.push_back(0xFF); file.push_back(0xD8);
		file.push_back(0xFF); file.push_back(0xE5); file.push_back(0xFF); file.push_back(0xFF);
		file.insert(file.end(), whole.begin() + 2, whole.end());
		SoftSurface s;
		LoadImageFile(s, file, false); //either answer is fine
		Check(true, "");
	}
}

//------------------------------------------------------------------ drawing one surface on another

static void TestBlit()
{
	const SoftSurface::eSurfaceType types[] = { SoftSurface::SURFACE_RGBA, SoftSurface::SURFACE_PALETTE_8BIT, SoftSurface::SURFACE_RGB };

	//(source type, destination type) pairs Blit handles
	const int pairs[][2] = { {0,0}, {1,0}, {1,1}, {0,1}, {0,2}, {2,2}, {2,0} };

	for (size_t p = 0; p < sizeof(pairs) / sizeof(pairs[0]); p++)
	{
		for (int alpha = 0; alpha < 2; alpha++)
		{
			g_currentCase = "blit, pair " + to_string(p) + (alpha ? " with alpha" : "");

			SoftSurface src, dst;
			Check(src.Init(8, 8, types[pairs[p][0]]), "src init");
			Check(dst.Init(16, 16, types[pairs[p][1]]), "dst init");
			memset(src.GetPixelData(), 0x40, src.GetPitch() * src.GetHeight());
			memset(dst.GetPixelData(), 0x11, dst.GetPitch() * dst.GetHeight());
			src.SetUsesAlpha(alpha == 1);

			//every one of these is partly or wholly outside one of the two surfaces
			const int spots[][6] =
			{
				{ 16, 0, 0, 0, 8, 8 }, { 0, 16, 0, 0, 8, 8 }, { 100, 100, 0, 0, 8, 8 }, { 17, 3, 0, 0, 0, 0 },
				{ -20, -20, 0, 0, 8, 8 }, { -3, -3, 0, 0, 8, 8 }, { 12, 12, 0, 0, 8, 8 },
				{ 0, 0, -4, -4, 8, 8 }, { 0, 0, 6, 6, 8, 8 }, { 0, 0, 9, 9, 8, 8 }, { 0, 0, 0, 0, -5, -5 },
				{ 0, 0, 0, 0, 1000, 1000 }, { 15, 15, 7, 7, 100, 100 }, { 0x7FFFFFF0, 3, 0, 0, 8, 8 },
			};

			for (size_t i = 0; i < sizeof(spots) / sizeof(spots[0]); i++)
			{
				dst.Blit(spots[i][0], spots[i][1], &src, spots[i][2], spots[i][3], spots[i][4], spots[i][5]);
			}
			Check(true, "");
		}
	}

	g_currentCase = "init";
	SoftSurface s;
	Check(!s.Init(-4, 4, SoftSurface::SURFACE_RGBA), "negative width should be refused");
	Check(!s.Init(70000, 70000, SoftSurface::SURFACE_RGBA), "70000 by 70000 should be refused");
	Check(s.Init(4, 4, SoftSurface::SURFACE_RGBA), "4 by 4 should work");
}

//------------------------------------------------------------------ the checks themselves

static void TestLayoutRules()
{
	g_currentCase = "ImageSafety";
	Check(ImageSafety::PixelBufferFits(640, 480, 4), "640x480 fits");
	Check(ImageSafety::PixelBufferFits(8192, 8192, 4), "8192x8192 fits");
	Check(!ImageSafety::PixelBufferFits(65536, 65536, 4), "65536x65536 doesn't fit");
	Check(!ImageSafety::PixelBufferFits(0, 5, 4), "zero width doesn't fit");
	Check(!ImageSafety::PixelBufferFits(-1, 5, 4), "negative width doesn't fit");
	Check(ImageSafety::RangeFits(10, 20, 30), "exact fit");
	Check(!ImageSafety::RangeFits(10, 21, 30), "one too many");
	Check(!ImageSafety::RangeFits(-1, 2, 30), "negative offset");
	Check(!ImageSafety::RangeFits(31, 0, 30), "offset past the end");
}

//------------------------------------------------------------------ --hash

static uint64 HashBytes(uint64 hash, const uint8 *pData, size_t size)
{
	for (size_t i = 0; i < size; i++)
	{
		hash ^= pData[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

static bool ReadAll(void *pDest, size_t size)
{
	return fread(pDest, 1, size, stdin) == size;
}

static int HashMode()
{
#ifdef _WIN32
	_setmode(_fileno(stdin), _O_BINARY);
#endif

	for (;;)
	{
		uint32 header[2];
		if (!ReadAll(header, sizeof(header))) return 0;

		vector<uint8> file(header[0]);
		if (header[0] && !ReadAll(&file[0], header[0])) return 0;

		//room behind the file, so a build of the loaders without the checks gets through more of them
		vector<uint8> padded(file);
		padded.resize(file.size() + 65536, 0);

		SoftSurface s;
		s.SetForceBlackAndWhiteOnBmpPalettes(true); //as RTDink loads its sprites
		const bool bOK = s.LoadFileFromMemory(&padded[0], SoftSurface::COLOR_KEY_WHITE, (int)file.size(), false, header[1] != 0);

		if (!bOK || !s.GetPixelData())
		{
			printf("fail\n");
		}
		else
		{
			uint64 hash = 14695981039346656037ULL;
			hash = HashBytes(hash, s.GetPixelData(), (size_t)s.GetPitch() * s.GetHeight());
			if (s.GetSurfaceType() == SoftSurface::SURFACE_PALETTE_8BIT)
			{
				hash = HashBytes(hash, (const uint8*)s.GetPalette(), (size_t)rt_min(s.GetPaletteColorCount(), 256) * 4);
			}
			printf("ok %d %d %d %d %d %d %016llx\n", s.GetWidth(), s.GetHeight(), (int)s.GetSurfaceType(), s.GetBytesPerPixel(),
				s.GetUsesAlpha() ? 1 : 0, s.GetSurfaceType() == SoftSurface::SURFACE_PALETTE_8BIT ? s.GetColorKeyPaletteIndex() : -1, hash);
		}
		fflush(stdout);
	}
}

//"--dump <image> <0|1> <out>" writes the decoded pixels (and palette) of one file, for looking at a difference --hash found
static int DumpMode(const char *pIn, bool bChecker, const char *pOut)
{
	FILE *fp = fopen(pIn, "rb");
	if (!fp) return 2;
	vector<uint8> file;
	uint8 chunk[4096];
	for (size_t got; (got = fread(chunk, 1, sizeof(chunk), fp)) > 0;) file.insert(file.end(), chunk, chunk + got);
	fclose(fp);

	vector<uint8> padded(file);
	padded.resize(file.size() + 65536, 0);

	SoftSurface s;
	s.SetForceBlackAndWhiteOnBmpPalettes(true);
	if (!s.LoadFileFromMemory(&padded[0], SoftSurface::COLOR_KEY_WHITE, (int)file.size(), false, bChecker) || !s.GetPixelData())
	{
		printf("fail\n");
		return 1;
	}

	fp = fopen(pOut, "wb");
	if (!fp) return 2;
	fwrite(s.GetPixelData(), 1, (size_t)s.GetPitch() * s.GetHeight(), fp);
	if (s.GetSurfaceType() == SoftSurface::SURFACE_PALETTE_8BIT) fwrite(s.GetPalette(), 4, rt_min(s.GetPaletteColorCount(), 256), fp);
	fclose(fp);
	printf("ok %d %d pitch %d\n", s.GetWidth(), s.GetHeight(), s.GetPitch());
	return 0;
}

int main(int argc, char *argv[])
{
	if (argc > 1 && strcmp(argv[1], "--hash") == 0) return HashMode();
	if (argc > 4 && strcmp(argv[1], "--dump") == 0) return DumpMode(argv[2], atoi(argv[3]) != 0, argv[4]);

	if (argc > 1 && strcmp(argv[1], "--blit") == 0)
	{
		TestBlit();
		return 0;
	}

	if (argc > 1 && strcmp(argv[1], "--count") == 0) g_onlyLoad = -2; //matches none of them
	if (argc > 2 && strcmp(argv[1], "--load") == 0) g_onlyLoad = atoi(argv[2]);

	if (g_onlyLoad != -1)
	{
		TestBMP();
		TestRTTEX();
		TestJPG();
		if (g_onlyLoad == -2) printf("%d\n", g_loadCount);
		return 0;
	}

	TestLayoutRules();
	TestBMP();
	TestRTTEX();
	TestJPG();
	TestBlit();

	printf("%d checks, %d failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
