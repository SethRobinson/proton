//Stand-ins for the engine pieces shared/Renderer/SoftSurface.cpp and
//JPGSurfaceLoader.cpp use, so tests/image_safety.cpp can build the image
//loaders without the rest of Proton.  This folder goes on the include path
//BEFORE shared/, so the headers here are found instead of the engine's
//(shared/ is still needed behind it for jpeglib and the file format headers).

#ifndef ImageTestPlatformPrecomp_h__
#define ImageTestPlatformPrecomp_h__

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cassert>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>

using namespace std;

typedef unsigned char uint8;
typedef unsigned short uint16;
typedef unsigned int uint32;
typedef unsigned long long uint64;
typedef short int16;
typedef int int32;
typedef unsigned char byte;

#define rt_min(rangeMin,rangeMax)    (((rangeMin) < (rangeMax)) ? (rangeMin) : (rangeMax))
#define rt_max(rangeMin,rangeMax)    (((rangeMin) > (rangeMax)) ? (rangeMin) : (rangeMax))
#define SAFE_DELETE(p)       { if(p) { delete (p);     (p)=NULL; } }
#define SAFE_DELETE_ARRAY(p) { if(p) { delete[] (p);   (p)=NULL; } }

const uint16 C_JPG_HEADER_MARKER = 55551;

//what the loaders log, so a test can look at it (and so a refused file doesn't spam the console)
inline vector<string> & GetImageTestLog()
{
	static vector<string> log;
	return log;
}

inline void ImageTestLog(const char *pFormat, va_list args)
{
	char buffer[2048];
	vsnprintf(buffer, sizeof(buffer), pFormat, args);
	if (GetImageTestLog().size() < 1000) GetImageTestLog().push_back(buffer);
}

inline void LogMsg(const char *pFormat, ...)
{
	va_list args;
	va_start(args, pFormat);
	ImageTestLog(pFormat, args);
	va_end(args);
}

inline void LogError(const char *pFormat, ...)
{
	va_list args;
	va_start(args, pFormat);
	ImageTestLog(pFormat, args);
	va_end(args);
}

struct glColorBytes
{
	glColorBytes(){};
	glColorBytes(uint8 _r, uint8 _g, uint8 _b, uint8 _a) : r(_r), g(_g), b(_b), a(_a){};
	bool Compare(const glColorBytes &c) {return *(int*)&r == *(int*)&c;}
	uint8 r,g,b,a;
};

struct CL_Vec2i
{
	int x, y;
};

struct rtRect
{
	rtRect(int, int, int, int) {}
};

//OpenGL: only SoftSurface's screen grabs and texture uploads touch it, and the test uses neither
#define GL_RGBA 0x1908
#define GL_RGB 0x1907
#define GL_UNSIGNED_BYTE 0x1401
#define CHECK_GL_ERROR()
inline void glReadPixels(int, int, int, int, int, int, void *) {}
inline int GetScreenSizeY() { return 0; }
inline bool InLandscapeGUIMode() { return false; }
inline bool IsPowerOf2(int n) { return (!(n & (n - 1))); }

class Surface
{
public:
	enum eTextureType { TYPE_DEFAULT, TYPE_GUI };
	enum eBlendingMode { BLENDING_NORMAL, BLENDING_PREMULTIPLIED_ALPHA };
	void SetTextureType(eTextureType) {}
	void InitBlankSurface(int, int) {}
	void UpdateSurfaceRect(rtRect, uint8 *, bool = false) {}
	void SetBlendingMode(eBlendingMode) {}
	void SetUsesAlpha(bool) {}
};

class BaseApp
{
public:
	void ModMemUsed(int) {}
	bool GetManualRotationMode() { return false; }
};

inline BaseApp * GetBaseApp()
{
	static BaseApp app;
	return &app;
}

inline bool IsBaseAppInitted() { return true; }

//a whole file read into memory, like the engine's (no packed files, no mounted zips)
class FileInstance
{
public:
	FileInstance(const string &fileName, bool = true) : m_size(0), m_pData(NULL) { Load(fileName); }
	~FileInstance() { SAFE_DELETE_ARRAY(m_pData); }

	bool Load(string fileName, bool = true)
	{
		SAFE_DELETE_ARRAY(m_pData);
		m_size = 0;
		FILE *fp = fopen(fileName.c_str(), "rb");
		if (!fp) return false;
		fseek(fp, 0, SEEK_END);
		long size = ftell(fp);
		fseek(fp, 0, SEEK_SET);
		if (size < 0) { fclose(fp); return false; }
		m_pData = new uint8[size + 1];
		m_pData[size] = 0;
		m_size = (int)fread(m_pData, 1, size, fp);
		fclose(fp);
		return true;
	}

	bool IsLoaded() { return m_pData != NULL; }
	uint8 * GetAsBytes() { return m_pData; }
	int GetSize() { return m_size; }

private:
	int m_size;
	uint8 *m_pData;
};

#endif // ImageTestPlatformPrecomp_h__
