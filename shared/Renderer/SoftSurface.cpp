#include "PlatformPrecomp.h"
#include "SoftSurface.h"
#include "FileSystem/FileManager.h"
#include "bitmap.h"
#include "util/MiscUtils.h"

#if !defined _CONSOLE && !defined GLAPI
#include "BaseApp.h" //only needed for the memory statistics counter
#endif

#include "JPGSurfaceLoader.h"
#include "stdio.h"
#include "util/RTFileFormat.h"
#include "ImageSafety.h"
#include <new>

SoftSurface::SoftSurface()
{
	m_pPixels = NULL;
	m_surfaceType = SURFACE_NONE;
	m_memUsed = 0;
	m_paletteColors = 0;
	m_bAutoPremultiplyAlpha = true;
	m_bHasPremultipliedAlpha = false;
	m_originalHeight = m_originalWidth = 0;
	m_height = m_width = 0;
	m_customColorKey = glColorBytes(0, 0, 0, 0);
	m_bForceBlackAndWhiteOnBmpPalettes = false;
}

SoftSurface::~SoftSurface()
{
	Kill();
}

void SoftSurface::Kill()
{
#if !defined _CONSOLE && !defined GLAPI
	if (m_pPixels && IsBaseAppInitted())
	{
		GetBaseApp()->ModMemUsed(-m_memUsed);
		m_memUsed = 0;
	}
#else
	m_memUsed = 0;
#endif


	SAFE_DELETE_ARRAY(m_pPixels);
	m_surfaceType = SURFACE_NONE;
	SetUsesAlpha(false);
	SetColorKeyType(COLOR_KEY_NONE);
	m_bModified = true;
}

bool SoftSurface::Init( int sizex, int sizey, eSurfaceType type, bool bRememberOriginalData )
{
	Kill();

	if (sizex < 0 || sizey < 0 || (sizex > 0 && sizey > 0 && !ImageSafety::PixelBufferFits(sizex, sizey, 4)))
	{
		LogError("SoftSurface::Init: can't make a surface of %d by %d", sizex, sizey);
		m_width = m_height = 0;
		m_originalWidth = m_originalHeight = 0;
		return false;
	}

	m_width = sizex;
	m_height = sizey;
	m_surfaceType = type;

	if (bRememberOriginalData)
	{
		if (m_originalWidth == 0)	m_originalWidth = m_width;
		if (m_originalHeight == 0) m_originalHeight = m_height;
	}
	else
	{
		m_originalWidth = m_width;
		m_originalHeight = m_height;
	}

	switch (type)
	{
	case SURFACE_PALETTE_8BIT:
		m_bytesPerPixel = 1;
		break;
	case SURFACE_RGBA:
		m_bytesPerPixel = 4;
		SetUsesAlpha(true);
		break;
	case SURFACE_RGB:
		m_bytesPerPixel = 3;
		break;

        default:;
}
	
	int dataSize = sizex*sizey*m_bytesPerPixel;
	assert(!m_pPixels);
	m_pPixels = new uint8[dataSize];
	m_usedPitch = sizex*m_bytesPerPixel;
	m_pitchOffset = 0;
	if (!m_pPixels)
	{
		assert(!"Out of mem?");
		return NULL;
	}
	IncreaseMemCounter(dataSize);
	return true;
	
}

void SoftSurface::FillColor( glColorBytes color )
{
	
	SetModified(true);

	if (m_surfaceType == SURFACE_RGBA)
	{
		glColorBytes *pSurf = (glColorBytes*)m_pPixels;

		for (int n=0; n < m_width*m_height; n++)
			{
				*pSurf = color;
				pSurf++;
			}
		
	} else if (m_surfaceType == SURFACE_RGB)
	{
		uint8 *pSurf = m_pPixels;

		for (int n=0; n < m_width*m_height; n+=1)
		{
			memcpy(pSurf, &color, 3);
			pSurf +=3;
			
		}

	} else if (m_surfaceType == SURFACE_PALETTE_8BIT)
	{
		int indexColor = color.r;
		//TODO: I believe Android has a memset bug where this will get set to 0 on pre 2.2 devices.. rewrite for them?
		memset(m_pPixels, indexColor, GetPitch() * GetHeight());

	} else
	{
		assert(!"We don't handle this type of surface yet");
	}
}

bool SoftSurface::LoadFile( string fName, eColorKeyType colorKey, bool addBasePath, bool bApplyCheckerboardFix)
{

	FileInstance f(fName, addBasePath);
	if (!f.IsLoaded()) return false;

	return LoadFileFromMemory(f.GetAsBytes(), colorKey, f.GetSize(), false, bApplyCheckerboardFix);
}

bool SoftSurface::SetPaletteFromBMP(const string fName, eColorKeyType colorKey)
{
	
	SetColorKeyType(colorKey);

	assert(GetSurfaceType() == SURFACE_PALETTE_8BIT && "Load a palette requires an 8 bit surface!");

	FileInstance f(fName);
	if (!f.IsLoaded()) 
	{
		//try again
		if (!f.Load(fName, false))
		{
			return false;

		}
	}
	
	//new way

	const int paletteOffset = 14 + (int)sizeof(BMPImageHeader);
	if (f.GetSize() < paletteOffset)
	{
		LogError("SetPaletteFromBMP: %s is too short to be a BMP", fName.c_str());
		return false;
	}

	uint8 *pPaletteData = f.GetAsBytes()+paletteOffset;

	uint32 colors = 256;
	uint32 colorsUsed;
	memcpy(&colorsUsed, f.GetAsBytes()+14+36, sizeof(uint32)); //instead of &pBmpImageInfo->ColorsUsed for alignment reasons

	if (colorsUsed != 0)
	{
		//looks like they don't use all the colors available
		colors = colorsUsed;
	}

	//never more than the palette holds or the file has
	colors = rt_min(colors, (uint32)C_MAX_PALETTE_SIZE);
	colors = rt_min(colors, (uint32)(f.GetSize() - paletteOffset) / 4);

	LoadPaletteDataFromBMPMemory(pPaletteData, (int)colors);
	return true; //success
}

void SoftSurface::SetColorKeyType(eColorKeyType colorKey)
{
	m_colorKeyType = colorKey;
}

glColorBytes SoftSurface::GetColorKeyColor()
{
	switch (GetColorKeyType())
	{
	case COLOR_KEY_WHITE:
		return glColorBytes(255,255,255,255);

	case COLOR_KEY_BLACK:
		return glColorBytes(0,0,0,255);

	case COLOR_KEY_MAGENTA:
		return glColorBytes(255,0,255,0);

	case COLOR_KEY_CUSTOM:
		return m_customColorKey;

        default:;
	}

	return glColorBytes(0,0,0,255);
}


void SoftSurface::CheckDinkColorKey()
{
	if (m_colorKeyType == COLOR_KEY_WHITE)
	{
		if (m_paletteColors == 256 && this->GetPalette()[255].Compare(glColorBytes(252, 252, 252, 255)))
		{
			m_colorKeyPaletteIndex = 255;

			/*
			if (GetSurfaceType() == SURFACE_PALETTE_8BIT)
			{
			}
			else
			{

				//let this count for white, especially for Dink
				m_customColorKey = glColorBytes(252, 252, 252, 255);
				m_colorKeyPaletteIndex = 255;
				SetColorKeyType(COLOR_KEY_CUSTOM);
				SetUsesAlpha(true);
			}
			*/
		}
	}

}

static uint32 ReadLittleEndian32(const uint8 *p)
{
	return uint32(p[0]) | (uint32(p[1]) << 8) | (uint32(p[2]) << 16) | (uint32(p[3]) << 24);
}

//Where one color channel lives inside a 32 bit BMP pixel, from its BI_BITFIELDS mask
struct BMPChannelMask
{
	BMPChannelMask(uint32 mask) : m_mask(mask), m_shift(0), m_max(0)
	{
		if (!m_mask) return;
		while (!((m_mask >> m_shift) & 1)) m_shift++;
		m_max = m_mask >> m_shift;
	}

	//returns the channel scaled to 0-255
	uint8 Extract(uint32 pixel) const
	{
		if (!m_max) return 0;
		uint32 v = (pixel & m_mask) >> m_shift;
		if (m_max == 255) return uint8(v);
		return uint8((uint64(v) * 255 + m_max / 2) / m_max);
	}

	uint32 m_mask;
	int m_shift;
	uint32 m_max;
};

//Converts a bottom-up 32 bit BMP's pixels to RGBA.  pMem is the start of the file.  BI_RGB files are BGRA, and BI_BITFIELDS
//files say where each channel is: GIMP and Photoshop write ARGB/XRGB masks in a V4/V5 header, a 40 byte header with
//BI_BITFIELDS has only three masks (no alpha).  The fourth byte of a BI_RGB pixel is officially unused, but many tools
//(and old Dink content) put alpha there, so it's still used as alpha... unless every pixel's alpha is 0, which is what
//MS Paint and other XRGB writers produce, and which would otherwise load as a completely invisible image.
void SoftSurface::Decode32BitBMPPixels(const uint8 *pMem, const uint8 *pPixelData, int totalPitch, glColorBytes *pImg)
{
	const uint8 *pHeader = &pMem[14];
	uint32 headerSize = ReadLittleEndian32(pHeader);
	uint32 compression = ReadLittleEndian32(pHeader + 16);

	uint32 redMask = 0x00FF0000, greenMask = 0x0000FF00, blueMask = 0x000000FF, alphaMask = 0xFF000000;
	if (compression == BMP_COMPRESSION_BITFIELDS)
	{
		//the three color masks are at the same spot for a 40 byte header (they follow it) and for V2-V5 headers (part of it)
		redMask = ReadLittleEndian32(pHeader + 40);
		greenMask = ReadLittleEndian32(pHeader + 44);
		blueMask = ReadLittleEndian32(pHeader + 48);
		alphaMask = headerSize >= 56 ? ReadLittleEndian32(pHeader + 52) : 0;
	}

	const BMPChannelMask red(redMask), green(greenMask), blue(blueMask);
	BMPChannelMask alpha(alphaMask);

	if (alphaMask)
	{
		bool bHasAlpha = false;
		for (int y = 0; y < m_height && !bHasAlpha; y++)
		{
			for (int x = 0; x < m_width; x++)
			{
				if (ReadLittleEndian32(&pPixelData[y * totalPitch + x * 4]) & alphaMask)
				{
					bHasAlpha = true;
					break;
				}
			}
		}
		if (!bHasAlpha) alpha = BMPChannelMask(0); //all zero, so it's really XRGB
	}

	for (int y = 0; y < m_height; y++)
	{
		for (int x = 0; x < m_width; x++)
		{
			uint32 pixel = ReadLittleEndian32(&pPixelData[(m_height - y - 1) * totalPitch + x * 4]);
			uint8 a = alpha.m_mask ? alpha.Extract(pixel) : 255;
			pImg[y * m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(red.Extract(pixel), green.Extract(pixel), blue.Extract(pixel), a));
		}
	}
}

//A 16 bit color channel widened to 8 bits by shifting it up (5 bits of 31 become 248), which is what the loaders have
//always done for 16 bit BMPs.  Alpha isn't widened this way (1 bit of alpha would come out 128), it uses Extract.
static uint8 Widen16BitBMPChannel(const BMPChannelMask &channel, uint32 pixel)
{
	if (!channel.m_max) return 0;
	uint32 v = (pixel & channel.m_mask) >> channel.m_shift;
	int bits = 0;
	while ((channel.m_max >> bits) && bits < 32) bits++;
	if (bits >= 8) return uint8(v >> (bits - 8));
	return uint8(v << (8 - bits));
}

//Converts a bottom-up 16 bit BMP's pixels to RGBA.  pMem is the start of the file.  BI_RGB files are X1R5G5B5, and
//BI_BITFIELDS files say where each channel is: R5G6B5 is the usual one (GIMP, Photoshop), a V4/V5 header can add an
//alpha mask (A1R5G5B5, A4R4G4B4).  Like the 32 bit case, an alpha channel that's 0 everywhere is ignored.
void SoftSurface::Decode16BitBMPPixels(const uint8 *pMem, const uint8 *pPixelData, int totalPitch, glColorBytes *pImg)
{
	const uint8 *pHeader = &pMem[14];
	uint32 headerSize = ReadLittleEndian32(pHeader);
	uint32 compression = ReadLittleEndian32(pHeader + 16);

	uint32 redMask = 0x7C00, greenMask = 0x03E0, blueMask = 0x001F, alphaMask = 0;
	if (compression == BMP_COMPRESSION_BITFIELDS)
	{
		redMask = ReadLittleEndian32(pHeader + 40) & 0xFFFF;
		greenMask = ReadLittleEndian32(pHeader + 44) & 0xFFFF;
		blueMask = ReadLittleEndian32(pHeader + 48) & 0xFFFF;
		alphaMask = headerSize >= 56 ? ReadLittleEndian32(pHeader + 52) & 0xFFFF : 0;
	}

	const BMPChannelMask red(redMask), green(greenMask), blue(blueMask);
	BMPChannelMask alpha(alphaMask);

	if (alphaMask)
	{
		bool bHasAlpha = false;
		for (int y = 0; y < m_height && !bHasAlpha; y++)
		{
			for (int x = 0; x < m_width; x++)
			{
				const uint8 *p = &pPixelData[y * totalPitch + x * 2];
				if ((uint32(p[0]) | (uint32(p[1]) << 8)) & alphaMask)
				{
					bHasAlpha = true;
					break;
				}
			}
		}
		if (!bHasAlpha) alpha = BMPChannelMask(0);
	}

	for (int y = 0; y < m_height; y++)
	{
		for (int x = 0; x < m_width; x++)
		{
			const uint8 *p = &pPixelData[(m_height - y - 1) * totalPitch + x * 2];
			uint32 pixel = uint32(p[0]) | (uint32(p[1]) << 8);
			uint8 a = alpha.m_mask ? alpha.Extract(pixel) : 255;
			pImg[y * m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(Widen16BitBMPChannel(red, pixel),
				Widen16BitBMPChannel(green, pixel), Widen16BitBMPChannel(blue, pixel), a));
		}
	}
}

//BMP rows are normally stored bottom-up.  A negative height means the file stores them top-down, which is what many
//newer tools write.  The loaders read bottom-up rows, so ReadBMPHeightAndRows gives them a bottom-up copy of a
//top-down file's rows (kept alive in rowCopy) and a positive height.  Returns false for an image it can't load
//(a zero size, or a compressed one stored top-down, which the format doesn't allow).
static bool ReadBMPHeightAndRows(const BMPImageHeader &info, uint8 *&pPixelData, int &height, std::vector<uint8> &rowCopy)
{
	int fileHeight = int(info.Height);
	if (fileHeight >= 0)
	{
		height = fileHeight;
		return true;
	}
	if (info.Height == 0x80000000u) return false; //can't be negated

	if (info.Compression != BMP_COMPRESSION_NONE && info.Compression != BMP_COMPRESSION_BITFIELDS)
	{
		LogError("A compressed BMP can't be stored top-down");
		return false;
	}

	height = -fileHeight;
	size_t rowBytes = ((size_t(info.Width) * info.BitCount + 31) / 32) * 4;
	rowCopy.resize(rowBytes * height);
	for (int y = 0; y < height; y++)
	{
		memcpy(&rowCopy[(height - y - 1) * rowBytes], &pPixelData[y * rowBytes], rowBytes);
	}
	if (!rowCopy.empty()) pPixelData = &rowCopy[0];
	return true;
}

//Special version that can modified checkerboard patterns to 32 bit shadows instead.  Changes by Dan Walma released under CC0 ( http://www.dinknetwork.com/forum.cgi?MID=200849#200860 )

//A BMP that stops before its last rows still loads (see ImageSafety::ReadBMPLayout).  The loaders below read whole
//rows straight from the file's buffer, so for such a file they get a copy that is as long as the header says, with
//zeros where the file has nothing.
class PaddedBMPCopy
{
public:
	PaddedBMPCopy() : m_pData(NULL) {}
	~PaddedBMPCopy() { delete [] m_pData; }

	//returns the buffer to read from (pMem itself when nothing is missing), or NULL if out of memory
	uint8 * Get(uint8 *pMem, int inputSize, const ImageSafety::BMPLayout &layout)
	{
		if (!layout.bPixelsCutShort) return pMem;

		m_pData = new (std::nothrow) uint8[layout.fileBytesNeeded];
		if (!m_pData) return NULL;

		memcpy(m_pData, pMem, inputSize);
		memset(m_pData + inputSize, 0, layout.fileBytesNeeded - inputSize);
		return m_pData;
	}

private:
	uint8 *m_pData;
};

bool SoftSurface::LoadBMPTextureCheckerBoardFix(uint8 *pMem, int inputSize)
{
	//everything the header claims is checked against the buffer before it's believed
	ImageSafety::BMPLayout layout;
	const char *pLayoutError = ImageSafety::ReadBMPLayout(pMem, ImageSafety::NormalizeInputSize(inputSize), layout);
	if (pLayoutError)
	{
		LogError("Can't load BMP: %s", pLayoutError);
		m_width = m_height = 0;
		m_originalWidth = m_originalHeight = 0;
		return false;
	}

	PaddedBMPCopy paddedCopy;
	pMem = paddedCopy.Get(pMem, inputSize, layout);
	if (!pMem)
	{
		LogError("Can't load BMP: out of memory");
		m_width = m_height = 0;
		m_originalWidth = m_originalHeight = 0;
		return false;
	}

	BMPImageHeader *pBmpImageInfo = (BMPImageHeader*)&pMem[14];
	//get around alignment issues
	BMPImageHeader bmpImageInfoCopy;
	memcpy(&bmpImageInfoCopy, &pMem[14], sizeof(BMPImageHeader));

	if (sizeof(BMPImageHeader) != 40)
	{
		LogMsg("SERIOUS ERROR: BMPImageHeader structure should be 40 bytes.  Packing set wrong in this compiler.");
	}

	unsigned short offsetToImageData;
	//LogMsg("mem cpy of image data pointer");

	memcpy(&offsetToImageData, &pMem[10], 2);
	uint8 *pPixelData = &pMem[offsetToImageData];

	std::vector<uint8> bottomUpRows; //only used by a top-down file
	int height = 0;
	if (!ReadBMPHeightAndRows(bmpImageInfoCopy, pPixelData, height, bottomUpRows)) return false;

	m_originalWidth = m_width = bmpImageInfoCopy.Width;
	m_originalHeight = m_height = height;

	uint16 bitCount;
	bitCount = bmpImageInfoCopy.BitCount;

	//m_width = pBmpImageInfo->Width;
	//m_height = pBmpImageInfo->Height;
	m_bytesPerPixel = bitCount / 8;
	int srcBytesPerPixel = m_bytesPerPixel;

	if (m_width == 0 || m_height == 0) return false;
	//note, yes, bmps are stored upside down, but so do our gl textures so we don't flip the Y

	switch (srcBytesPerPixel)
	{
	case 0: //1 bit

		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	case 1:

		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	case 2:
		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	case 3:

		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;

		break;

	case 4:
		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	default:
		LogError("Don't handle %d bit bmps yet", bmpImageInfoCopy.BitCount);
		return false;

	}

	switch (bmpImageInfoCopy.Compression)
	{
	case BMP_COMPRESSION_NONE:
		break;

	case BMP_COMPRESSION_RLE8:
		break;

	case BMP_COMPRESSION_BITFIELDS:
		//channel masks, what GIMP/Photoshop export: Decode16BitBMPPixels and Decode32BitBMPPixels handle them
		if (srcBytesPerPixel != 2 && srcBytesPerPixel != 4)
		{
			LogError("Don't handle %d bit bitfield bitmaps yet", bmpImageInfoCopy.BitCount);
			return false;
		}
		break;

	default:

		LogError("Don't handle this kind of compressed bitmap yet");
		return false;
	}


	m_usedPitch = m_width * m_bytesPerPixel;
	m_pitchOffset = 0;

	while ((m_usedPitch + m_pitchOffset) % 4) { m_pitchOffset++; } //what's needed to pad it to a 32 byte boundry

	int dataSize = (m_usedPitch + m_pitchOffset)*m_height;
	assert(!m_pPixels);

	m_pPixels = new uint8[dataSize*m_bytesPerPixel];
	if (!m_pPixels) return false;

	if (srcBytesPerPixel == 0)
	{
		//convert 1 bit to 32
#ifdef _DEBUG

		LogMsg("0 bit, or whatever");
#endif
		int colors = 2;

		if (bmpImageInfoCopy.ColorsUsed != 0)
		{
			//looks like they don't use all the colors available
			colors = bmpImageInfoCopy.ColorsUsed;
		}

		//load the palette info.  Note:  Bitmaps are BGR format
		uint8 *pPaletteData = pMem + layout.paletteOffset;
		colors = layout.paletteColors; //no more than the palette holds and the file has
		LoadPaletteDataFromBMPMemory(pPaletteData, colors);


		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = (m_width + 7) / 8; //a partly used last byte still counts
		int srcPitchOffset = 0;
		while ((srcUsedPitch + srcPitchOffset) % 4) { srcPitchOffset++; } //what's needed to pad it to a 32 byte boundry
		int totalPitch = srcUsedPitch + srcPitchOffset;

		for (int y = 0; y < m_height; y++)
		{
			for (int x = 0; x < m_width; x++)
			{
				//first calculate the byte where the bit we want would be in.. fast?  No, but so what, who even uses 1-bit bmps!
				uint8 *pByte = &pPixelData[(m_height - y - 1)*totalPitch + (x / 8)];
				uint8 colorIndex = 0;

				if (*pByte & 1 << (x % 8)) //first figuring out which bit we want (the x%8 figures it out) from pByte, then shifting and getting it
				{
					colorIndex = 1;
				}

				pImg[y*m_width + x] = GetFinalRGBAColorWithColorKey(m_palette[colorIndex]);
			}
		}

		ConvertCheckboardToAlpha(pImg);

		if (GetSurfaceType() == SURFACE_RGBA)
		{
			if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
			{
				PreMultiplyAlpha();
			}
		}


		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	}
	else if (srcBytesPerPixel == 1)
	{
		//load the palette info.  Note:  Bitmaps are BGR format
		int colors = 256;
		if (bmpImageInfoCopy.ColorsUsed != 0)
		{
			//looks like they don't use all the colors available
			colors = bmpImageInfoCopy.ColorsUsed;
		}
		uint8 *pPaletteData = pMem + layout.paletteOffset;
		colors = layout.paletteColors; //no more than the palette holds and the file has
		LoadPaletteDataFromBMPMemory(pPaletteData, colors);
		if (bmpImageInfoCopy.Compression == BMP_COMPRESSION_RLE8)
		{
			memset(m_pPixels, 0, dataSize); //the stream may skip pixels, and those shouldn't be whatever was in memory
			if (!RLE8BitDecompress(m_pPixels, pPixelData, dataSize, layout.pixelBytesAvailable))
			{
				LogError("Error decompressing RLE bitmap");
				SAFE_DELETE_ARRAY(m_pPixels);
				m_surfaceType = SURFACE_NONE;
				return false;
			}
		}
		else
		{

			glColorBytes *pImg = (glColorBytes*)m_pPixels;

			int srcUsedPitch = m_width * srcBytesPerPixel;
			int srcPitchOffset = 0;
			while ((srcUsedPitch + srcPitchOffset) % 4) { srcPitchOffset++; } //what's needed to pad it to a 32 byte boundry
			int totalPitch = srcUsedPitch + srcPitchOffset;

			CheckDinkColorKey();

			uint8 pByte;

			for (int y = 0; y < m_height; y++)
			{
				for (int x = 0; x < m_width; x++)
				{
					pByte = pPixelData[((m_height - y - 1)*totalPitch) + x * 1];

					if (int(pByte) == m_colorKeyPaletteIndex)
					{
						//transparent
						pImg[y*m_width + x] = glColorBytes(0, 0, 0, 0);
					}
					else
					{
						pImg[y*m_width + x] = m_palette[pByte];
					}
				}
			}
			ConvertCheckboardToAlpha(pImg);
		}

	}
	else if (srcBytesPerPixel == 2)
	{
		//convert 16 bit to 32
		//LogMsg("16 bit");

		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = m_width * srcBytesPerPixel;
		int srcPitchOffset = 0;
		while ((srcUsedPitch + srcPitchOffset) % 4) { srcPitchOffset++; } //what's needed to pad it to a 32 bit boundry
		int totalPitch = srcUsedPitch + srcPitchOffset;

		Decode16BitBMPPixels(pMem, pPixelData, totalPitch, pImg);

		ConvertCheckboardToAlpha(pImg);

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}

		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	}
	else if (srcBytesPerPixel == 3)
	{
		//convert 24 bit bmp to 32 bit rgba
#ifdef _DEBUG
		//LogMsg("24 bit");
#endif

		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = m_width * srcBytesPerPixel;
		int srcPitchOffset = 0;
		while ((srcUsedPitch + srcPitchOffset) % 4) { srcPitchOffset++; } //what's needed to pad it to a 32 byte boundry
		int totalPitch = srcUsedPitch + srcPitchOffset;

		for (int y = 0; y < m_height; y++)
		{
			for (int x = 0; x < m_width; x++)
			{
				uint8 *pSrc = &pPixelData[((m_height - y - 1)*totalPitch) + x * 3];
				pImg[y*m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(pSrc[2], pSrc[1], pSrc[0], 255));
			}
		}

		ConvertCheckboardToAlpha(pImg);

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}


	}
	else if (srcBytesPerPixel == 4)
	{
		//convert 32 bit bmp to 32 bit rgba
#ifdef _DEBUG

		//LogMsg("32 bit");
#endif
		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int totalPitch = m_width * srcBytesPerPixel; //32 bit rows never need padding
		Decode32BitBMPPixels(pMem, pPixelData, totalPitch, pImg);

		ConvertCheckboardToAlpha(pImg);

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}

		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	}
	else
	{
		assert(!"Unhandled");
	}

	if (m_bytesPerPixel == 4 && GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
	{
		SetHasPremultipliedAlpha(true);
	}

	if (GetColorKeyType() != COLOR_KEY_NONE)
	{
		m_bUsesAlpha = true;
	}

	assert(GetWidth() && GetHeight());

	IncreaseMemCounter(dataSize);
	return true;
}

#ifdef RT_PNG_SUPPORT
void ReadDataFromInputStream(png_structp png_ptr, png_bytep outBytes,
	png_size_t byteCountToRead)
{
	png_voidp io_ptr = png_get_io_ptr(png_ptr);
	if (io_ptr == NULL)
		return;   
	std::pair<unsigned char*, int>& inputStream = *(std::pair<unsigned char*, int>*)io_ptr;
	if (inputStream.second < 0 || byteCountToRead > (png_size_t)inputStream.second)
	{
		//the file ends before the image does.  (Handing libpng fewer bytes than it asked for would leave it
		//working on whatever was in its buffer.)
		inputStream.second = 0;
		png_error(png_ptr, "PNG data is cut short");
		return;
	}
	int length = (int)byteCountToRead;
	memcpy(outBytes, inputStream.first, length);
	inputStream.first += length;
	inputStream.second -= length;
}

bool SoftSurface::LoadPNGTexture(uint8 *pMem, int inputSize, bool bApplyCheckerBoardFix)
{
	png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);

	if (!png_ptr)
	{
		LogError("png_create_read_struct failed");
		return false;
	}

	png_infop info_ptr = png_create_info_struct(png_ptr);
	if (!info_ptr)
	{
		LogError("png_create_info_struct failed");
		png_destroy_read_struct(&png_ptr, NULL, NULL);
		return false;
	}

	//libpng reports every problem with the file by jumping back here, so what was allocated on the way is kept
	//where this can free it
	png_bytep * volatile row_pointers = NULL;
	png_byte * volatile pRowData = NULL;

	if (setjmp(png_jmpbuf(png_ptr)))
	{
		LogError("Error reading PNG");
		png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
		SAFE_DELETE_ARRAY(row_pointers);
		SAFE_DELETE_ARRAY(pRowData);
		SAFE_DELETE_ARRAY(m_pPixels);
		m_width = m_height = 0;
		return false;
	}

	// 8 = skip past png header
	std::pair<unsigned char*, int> lPair = std::make_pair(pMem + 8, ImageSafety::NormalizeInputSize(inputSize) - 8);
	png_set_read_fn(png_ptr, &lPair, ReadDataFromInputStream);
	png_set_sig_bytes(png_ptr, 8);

	png_read_info(png_ptr, info_ptr);

	m_width = png_get_image_width(png_ptr, info_ptr);
	m_height = png_get_image_height(png_ptr, info_ptr);
	png_byte color_type = png_get_color_type(png_ptr, info_ptr);
	png_byte bit_depth = png_get_bit_depth(png_ptr, info_ptr);
	m_bytesPerPixel = 4;
	m_usedPitch = m_width * m_bytesPerPixel;
	m_pitchOffset = 0;

	// Convert from palette image to RGB image
	if (color_type == PNG_COLOR_TYPE_PALETTE)
		png_set_palette_to_rgb(png_ptr);

	// Convert from weird gray bits to bytes
	if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
		png_set_expand_gray_1_2_4_to_8(png_ptr);

	// Not sure; this was recommended at http://www.libpng.org/pub/png/libpng-1.2.5-manual.html
	if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) 
		png_set_tRNS_to_alpha(png_ptr);

	// Downgrade from 16-bit png to 8-bit png
	if (bit_depth == 16)
		png_set_strip_16(png_ptr);

	// Read the new info, after trying to 'normalize' the png to RGB / RGBA as much as possible.
	png_read_update_info(png_ptr, info_ptr);

	m_width = png_get_image_width(png_ptr, info_ptr);
	m_height = png_get_image_height(png_ptr, info_ptr);
	color_type = png_get_color_type(png_ptr, info_ptr);
	bit_depth = png_get_bit_depth(png_ptr, info_ptr);
	m_usedPitch = m_width * m_bytesPerPixel;

	const size_t rowBytes = png_get_rowbytes(png_ptr, info_ptr);

	//the conversions asked for above leave 1, 3 or 4 bytes a pixel, anything else isn't decoded below
	if (!ImageSafety::PixelBufferFits(m_width, m_height, m_bytesPerPixel) || rowBytes > (size_t)m_width * 4)
	{
		LogError("Can't load PNG: unhandled size or format (%d by %d)", m_width, m_height);
		png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
		m_width = m_height = 0;
		return false;
	}

	/* read file */
	m_pPixels = new uint8[m_width*m_height*m_bytesPerPixel];
	glColorBytes *pImg = (glColorBytes*)m_pPixels;

	pRowData = new png_byte[rowBytes * m_height];
	row_pointers = new png_bytep[m_height];
	for (int y = 0; y<m_height; y++)
		row_pointers[y] = pRowData + rowBytes * y;

	png_read_image(png_ptr, row_pointers);

	switch (color_type)
	{
	case PNG_COLOR_TYPE_GRAY:
	{
		if (bit_depth == 8)
		{
			m_surfaceType = SURFACE_RGBA;
			CheckDinkColorKey();
			for (int y = 0; y < m_height; y++)
			{
				for (int x = 0; x < m_width; x++)
				{
					uint8 pSrc = row_pointers[y][x];
					pImg[y*m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(pSrc, pSrc, pSrc, 255));
				}
			}
		}
		else
		{
			LogError("Unsupported PNG bit_depth (must be 8).\n");
		}
		break;
	}
	case PNG_COLOR_TYPE_RGB:
	{
		if (bit_depth == 8)
		{
			m_surfaceType = SURFACE_RGBA;
			CheckDinkColorKey();
			for (int y = 0; y < m_height; y++)
			{
				for (int x = 0; x < m_width; x++)
				{
					uint8 *pSrc = &row_pointers[y][x * 3];
					pImg[y*m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(pSrc[0], pSrc[1], pSrc[2], 255));
				}
			}
		}
		else
		{
			LogError("Unsupported PNG bit_depth (must be 8).\n");
		}
		break;
	}
	case PNG_COLOR_TYPE_RGB_ALPHA:
	{
		if (bit_depth == 8)
		{
			m_surfaceType = SURFACE_RGBA;
			CheckDinkColorKey();
			for (int y = 0; y < m_height; y++)
			{
				for (int x = 0; x < m_width; x++)
				{
					uint8 *pSrc = &row_pointers[y][x * 4];
					pImg[y*m_width + x] = GetFinalRGBAColorWithColorKey(glColorBytes(pSrc[0], pSrc[1], pSrc[2], pSrc[3]));
				}
			}
		}
		else
		{
			LogError("Unsupported PNG bit_depth (must be 8).\n");
		}
		break;
	}
	default:
		LogError("Unsupported PNG ColorType enum value.\n");
		SAFE_DELETE_ARRAY(row_pointers);
		SAFE_DELETE_ARRAY(pRowData);
		png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
		return false;
	}
	SAFE_DELETE_ARRAY(row_pointers);
	SAFE_DELETE_ARRAY(pRowData);
	
	//png_read_image(png_ptr, (png_bytepp)m_pPixels);
	
	if (bApplyCheckerBoardFix)
	{
		ConvertCheckboardToAlpha(pImg);
	}
	
	png_destroy_read_struct(&png_ptr, &info_ptr, NULL);

	m_bUsesAlpha = true;
	
	assert(GetWidth() && GetHeight());
	m_originalWidth = GetWidth();
	m_originalHeight = GetHeight();

	assert(m_surfaceType == SURFACE_RGBA);
	IncreaseMemCounter(m_width*m_height*m_bytesPerPixel);
	return true;
}


void SoftSurface::LoadPaletteDataFromPNG(png_structp png_ptr, png_infop info_ptr)
{
	png_color* pngPalette;
	png_get_PLTE(png_ptr, info_ptr, &pngPalette, &m_paletteColors);
	glColorBytes colorKeyColor = GetColorKeyColor();
	SetUsesAlpha(false);
	m_colorKeyPaletteIndex = -1;

	for (int i = 0; i < m_paletteColors; i++)
	{
		m_palette[i] = glColorBytes(pngPalette[i].red, pngPalette[i].green, pngPalette[i].blue, 255);

		if (GetColorKeyType() != COLOR_KEY_NONE)
		{
			if (m_palette[i].r == colorKeyColor.r && m_palette[i].g == colorKeyColor.g && m_palette[i].b == colorKeyColor.b)
			{
				m_palette[i] = glColorBytes(0, 0, 0, 0); //transparent and black
				if (m_colorKeyPaletteIndex == -1) m_colorKeyPaletteIndex = i; //set the first instance of this color found as the "color key index"
			}
		}
	}

	if (m_colorKeyPaletteIndex != -1)
	{
		SetUsesAlpha(true);
	}

	CheckDinkColorKey();

}
#endif

const int g_fCheckerboardFixAlphaLimit = 128;

//ConvertCheckboardToAlpha by Dan Walma released under CC0 ( http://www.dinknetwork.com/forum.cgi?MID=200849#200860 )
void SoftSurface::ConvertCheckboardToAlpha(glColorBytes * pImg)
{
	SetUsesAlpha(true);

	// Goal: Find a 'checkerboard'-like pixel (a solid pixel that has transparent pixels at top/bottom/left/right)
	// Then, make this pixel transparent, and add this pixel's color into the surrounding pixels, and make the
	// adjacent pixel somewhat visible.
	if (m_height > 1 && m_width > 1)
	{
		for (int y = 0; y < m_height; y++)
		{
			for (int x = 0; x < m_width; x++)
			{
				glColorBytes & lThisPixel = pImg[y*m_width + x];

				// Find a solid pixel
				if (IsCheckerboardSolidShadowPixel(pImg, x, y, lThisPixel))
				{
					// Make this pixel transparent
					lThisPixel.a = g_fCheckerboardFixAlphaLimit;
					// 'Darken' the pixel, otherwise it looks suuuper bright.
					lThisPixel.r /= 2;
					lThisPixel.g /= 2;
					lThisPixel.b /= 2;

					glColorBytes *lTopPixel = (y == 0 ? NULL : &pImg[(y - 1)*m_width + x]);
					glColorBytes *lLeftPixel = (x == 0 ? NULL : &pImg[y*m_width + (x - 1)]);
					glColorBytes *lBottomPixel = (y == (m_height - 1) ? NULL : &pImg[(y + 1)*m_width + x]);
					glColorBytes *lRightPixel = (x == (m_width - 1) ? NULL : &pImg[y*m_width + x + 1]);

					FadeCheckerboardAlphaPixel(lTopPixel, lThisPixel);
					FadeCheckerboardAlphaPixel(lLeftPixel, lThisPixel);
					FadeCheckerboardAlphaPixel(lRightPixel, lThisPixel);
					FadeCheckerboardAlphaPixel(lBottomPixel, lThisPixel);
				}
			}
		}
	}
}

//IsCheckerboardAlphaShadowPixel by Dan Walma released under CC0 ( http://www.dinknetwork.com/forum.cgi?MID=200849#200860 )
bool SoftSurface::IsCheckerboardAlphaShadowPixel(const glColorBytes * aPixel)
{
	return (aPixel == NULL || aPixel->a < g_fCheckerboardFixAlphaLimit);
}

//IsCheckerboardSolidShadowPixel by Dan Walma released under CC0 ( http://www.dinknetwork.com/forum.cgi?MID=200849#200860 )
bool SoftSurface::IsCheckerboardSolidShadowPixel(glColorBytes * pImg, int x, int y, const glColorBytes & aPixel)
{
	bool lResult = false;
	// Find a solid pixel
	if (aPixel.a == 255)
	{
		glColorBytes* lTopPixel = (y == 0 ? NULL : &pImg[(y - 1)*m_width + x]);
		bool lTopPixelAlpha = IsCheckerboardAlphaShadowPixel(lTopPixel);
		glColorBytes* lLeftPixel = (x == 0 ? NULL : &pImg[y*m_width + (x - 1)]);
		bool lLeftPixelAlpha = IsCheckerboardAlphaShadowPixel(lLeftPixel);
		glColorBytes* lBottomPixel = (y == (m_height - 1) ? NULL : &pImg[(y + 1)*m_width + x]);
		bool lBottomPixelAlpha = IsCheckerboardAlphaShadowPixel(lBottomPixel);
		glColorBytes* lRightPixel = (x == (m_width - 1) ? NULL : &pImg[y*m_width + x + 1]);
		bool lRightPixelAlpha = IsCheckerboardAlphaShadowPixel(lRightPixel);

		int lAdjacentAlphaPixelCount = 0;
		if (lTopPixelAlpha)
		{
			lAdjacentAlphaPixelCount += 1;
		}
		if (lLeftPixelAlpha)
		{
			lAdjacentAlphaPixelCount += 1;
		}
		if (lBottomPixelAlpha)
		{
			lAdjacentAlphaPixelCount += 1;
		}
		if (lRightPixelAlpha)
		{
			lAdjacentAlphaPixelCount += 1;
		}

		if (lAdjacentAlphaPixelCount == 4)
		{
			// If we're surrounded by alpha pixels, that means that we're a shadow pixel!
			lResult = true;
		}
		else if (lAdjacentAlphaPixelCount == 3)
		{
			// Let's imagine where a shadow meets a sprite:
			// P = Sprite
			// X = Shadow
			// 
			//   ABCDEFGHIJKL
			// 1   PPPPPPPPP
			// 2  PPPPPPPPPP
			// 3  X X X X X X
			// 4 X X X X X X
			//
			// We would want all pixels on row 3 to be identified as shadow pixels.
			// But, the 'P' pixels at B2 and K2 should not.
			// 
			// We can do this by checking to see if we have any kiddy-corner shadow pixels.
			glColorBytes* lTopLeftPixel = ((y == 0 || x == 0)? NULL : &pImg[(y - 1)*m_width + (x - 1)]);
			bool lTopLeftPixelAlpha = (lTopLeftPixel == NULL || lTopLeftPixel->a != 255);
			glColorBytes* lTopRightPixel = ((y == 0 || x == (m_width - 1)) ? NULL : &pImg[(y - 1)*m_width + (x + 1 )]);
			bool lTopRightPixelAlpha = (lTopRightPixel == NULL || lTopRightPixel->a != 255);
			glColorBytes* lBottomLeftPixel = ((y == (m_height - 1) || x == 0) ? NULL : &pImg[(y + 1)*m_width + (x - 1)]);
			bool lBottomLeftPixelAlpha = (lBottomLeftPixel == NULL || lBottomLeftPixel->a != 255);
			glColorBytes* lBottomRightPixel = ((y == (m_height - 1) || x == (m_width - 1)) ? NULL : &pImg[(y + 1)*m_width + (x + 1)]);
			bool lBottomRightPixelAlpha = (lBottomRightPixel == NULL || lBottomRightPixel->a != 255);

			if (lTopPixelAlpha && !lTopLeftPixelAlpha && !lTopRightPixelAlpha)
			{
				lResult = true;
			}
			else if (lLeftPixelAlpha && !lTopLeftPixelAlpha && !lBottomLeftPixelAlpha)
			{
				lResult = true;
			}
			else if (lRightPixelAlpha && !lTopRightPixelAlpha && !lBottomRightPixelAlpha)
			{
				lResult = true;
			}
			else if (lBottomPixelAlpha && !lBottomLeftPixelAlpha && !lBottomRightPixelAlpha)
			{
				lResult = true;
			}
		}
	}
	return lResult;
}

//FadeCheckerboardAlphaPixel by Dan Walma released under CC0 ( http://www.dinknetwork.com/forum.cgi?MID=200849#200860 )
void SoftSurface::FadeCheckerboardAlphaPixel(glColorBytes * aDestination, const glColorBytes & aSource)
{
	static const glColorBytes lTransparentBlack(0, 0, 0, 0);

	// Add this color to adjacent pixels
	if (aDestination != NULL && aDestination->a < g_fCheckerboardFixAlphaLimit)
	{
		// If transparent, make sure 'black' transparent.
		if (aDestination->a == 0)
		{
			memcpy(aDestination, &lTransparentBlack, sizeof(lTransparentBlack));
		}
		aDestination->r += aSource.r / 4;
		aDestination->g += aSource.g / 4;
		aDestination->b += aSource.b / 4;
		aDestination->a += 32;
	}
}

bool SoftSurface::LoadBMPTexture(uint8 *pMem, int inputSize)
{
	//everything the header claims is checked against the buffer before it's believed
	ImageSafety::BMPLayout layout;
	const char *pLayoutError = ImageSafety::ReadBMPLayout(pMem, ImageSafety::NormalizeInputSize(inputSize), layout);
	if (pLayoutError)
	{
		LogError("Can't load BMP: %s", pLayoutError);
		m_width = m_height = 0;
		m_originalWidth = m_originalHeight = 0;
		return false;
	}

	PaddedBMPCopy paddedCopy;
	pMem = paddedCopy.Get(pMem, inputSize, layout);
	if (!pMem)
	{
		LogError("Can't load BMP: out of memory");
		m_width = m_height = 0;
		m_originalWidth = m_originalHeight = 0;
		return false;
	}


	BMPImageHeader *pBmpImageInfo = (BMPImageHeader*)&pMem[14];

	//get around alignment issues
	BMPImageHeader bmpImageInfoCopy;
	memcpy(&bmpImageInfoCopy, &pMem[14], sizeof(BMPImageHeader) );

	if ( sizeof(BMPImageHeader) != 40)
	{
		LogMsg("SERIOUS ERROR: BMPImageHeader structure should be 40 bytes.  Packing set wrong in this compiler.");
	}

	unsigned short offsetToImageData;
	//LogMsg("mem cpy of image data pointer");

	memcpy(&offsetToImageData, &pMem[10], 2);
	uint8 *pPixelData = &pMem[offsetToImageData];

	std::vector<uint8> bottomUpRows; //only used by a top-down file
	int height = 0;
	if (!ReadBMPHeightAndRows(bmpImageInfoCopy, pPixelData, height, bottomUpRows)) return false;

	m_originalWidth = m_width = bmpImageInfoCopy.Width;
	m_originalHeight = m_height = height;

	uint16 bitCount;
	bitCount = bmpImageInfoCopy.BitCount;

	//m_width = pBmpImageInfo->Width;
	//m_height = pBmpImageInfo->Height;
	m_bytesPerPixel = bitCount/8;
	int srcBytesPerPixel = m_bytesPerPixel;

	if (m_width == 0 || m_height == 0) return false;
	//note, yes, bmps are stored upside down, but so do our gl textures so we don't flip the Y

	switch (srcBytesPerPixel)
	{
	case 0: //1 bit

		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	case 1:

		m_surfaceType = SURFACE_PALETTE_8BIT;
		break;

	case 2:
		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	case 3:

		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;

		break;

	case 4:
		m_surfaceType = SURFACE_RGBA;
		m_bytesPerPixel = 4;
		break;

	default:
		LogError("Don't handle %d bit bmps yet", bmpImageInfoCopy.BitCount);
		return false;

	} 

	switch (bmpImageInfoCopy.Compression)
	{
	case BMP_COMPRESSION_NONE:
		break;

	case BMP_COMPRESSION_RLE8:
		break;
	case BMP_COMPRESSION_BITFIELDS:
		//channel masks, what GIMP/Photoshop export: Decode16BitBMPPixels and Decode32BitBMPPixels handle them
		if (srcBytesPerPixel != 2 && srcBytesPerPixel != 4)
		{
			LogError("Don't handle %d bit bitfield bitmaps yet", bmpImageInfoCopy.BitCount);
			return false;
		}
		break;

	default:

		LogError("Don't handle this kind of compressed bitmap yet");
		return false;
	}


	m_usedPitch = m_width * m_bytesPerPixel;
	m_pitchOffset = 0;

	while ((m_usedPitch+m_pitchOffset)%4) {m_pitchOffset++;} //what's needed to pad it to a 32 byte boundry

	int dataSize = (m_usedPitch+m_pitchOffset)*m_height;
	assert(!m_pPixels);
	m_pPixels = new uint8[dataSize*m_bytesPerPixel];
	if (!m_pPixels) return false;

	if (srcBytesPerPixel == 0)
	{
		//convert 1 bit to 32
#ifdef _DEBUG

		LogMsg("0 bit, or whatever");
#endif
		int colors = 2;

		if (bmpImageInfoCopy.ColorsUsed != 0)
		{
			//looks like they don't use all the colors available
			colors = bmpImageInfoCopy.ColorsUsed;
		}

		//load the palette info.  Note:  Bitmaps are BGR format
		uint8 *pPaletteData = pMem + layout.paletteOffset;
		colors = layout.paletteColors; //no more than the palette holds and the file has
		LoadPaletteDataFromBMPMemory(pPaletteData, colors);

		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = (m_width + 7) / 8; //a partly used last byte still counts
		int srcPitchOffset = 0;
		while ((srcUsedPitch+srcPitchOffset)%4) {srcPitchOffset++;} //what's needed to pad it to a 32 byte boundry
		int totalPitch = srcUsedPitch+srcPitchOffset;

		for (int y=0; y < m_height; y++)
		{
			for (int x=0; x < m_width; x++)
			{
				//first calculate the byte where the bit we want would be in.. fast?  No, but so what, who even uses 1-bit bmps!
				uint8 *pByte = &pPixelData[(m_height-y-1)*totalPitch+(x/8)];
				uint8 colorIndex = 0;

				if (*pByte & 1<< (x%8) ) //first figuring out which bit we want (the x%8 figures it out) from pByte, then shifting and getting it
				{
					colorIndex = 1;
				} 

				pImg[y*m_width+x] = GetFinalRGBAColorWithColorKey(m_palette[colorIndex]);
			}
		}

		if (GetSurfaceType() == SURFACE_RGBA)
		{
			if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
			{
				PreMultiplyAlpha();
			}
		}


		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	} else if (srcBytesPerPixel == 1)
	{
	
		if (bmpImageInfoCopy.Compression == BMP_COMPRESSION_RLE8)
		{
			memset(m_pPixels, 0, dataSize); //the stream may skip pixels, and those shouldn't be whatever was in memory
			if (!RLE8BitDecompress(m_pPixels, pPixelData, dataSize, layout.pixelBytesAvailable))
			{
				LogError("Error decompressing RLE bitmap");
				SAFE_DELETE_ARRAY(m_pPixels);
				m_surfaceType = SURFACE_NONE;
				return false;
			}
		} else
		{
			memcpy(m_pPixels, pPixelData, dataSize);
		}

		int colors = 256;
		if (bmpImageInfoCopy.ColorsUsed != 0)
		{
			//looks like they don't use all the colors available
			colors = bmpImageInfoCopy.ColorsUsed;
		}

		//load the palette info.  Note:  Bitmaps are BGR format

		uint8 *pPaletteData = pMem + layout.paletteOffset;
		colors = layout.paletteColors; //no more than the palette holds and the file has
		LoadPaletteDataFromBMPMemory(pPaletteData, colors);

	}else if (srcBytesPerPixel == 2)
	{
		//convert 16 bit to 32
		//LogMsg("16 bit");

		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = m_width * srcBytesPerPixel;
		int srcPitchOffset = 0;
		while ((srcUsedPitch+srcPitchOffset)%4) {srcPitchOffset++;} //what's needed to pad it to a 32 byte boundry
		int totalPitch = srcUsedPitch+srcPitchOffset;

		Decode16BitBMPPixels(pMem, pPixelData, totalPitch, pImg);

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}

		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	} else if (srcBytesPerPixel == 3)
	{
		//convert 24 bit bmp to 32 bit rgba
#ifdef _DEBUG
//LogMsg("24 bit");
#endif

		//Write a poem

		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int srcUsedPitch = m_width * srcBytesPerPixel;
		int srcPitchOffset = 0;
		while ((srcUsedPitch+srcPitchOffset)%4) {srcPitchOffset++;} //what's needed to pad it to a 32 byte boundry
		int totalPitch = srcUsedPitch+srcPitchOffset;

		for (int y=0; y < m_height; y++)
		{
			for (int x=0; x < m_width; x++)
			{
				uint8 *pSrc = &pPixelData[ ((m_height-y-1)*totalPitch)+x*3];
				pImg[y*m_width+x] = GetFinalRGBAColorWithColorKey(glColorBytes(pSrc[2], pSrc[1], pSrc[0], 255));
			}
		}

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}


	} else if (srcBytesPerPixel == 4)
	{
		//convert 32 bit bmp to 32 bit rgba
#ifdef _DEBUG
	
		//LogMsg("32 bit");
#endif
		glColorBytes *pImg = (glColorBytes*)m_pPixels;

		int totalPitch = m_width * srcBytesPerPixel; //32 bit rows never need padding
		Decode32BitBMPPixels(pMem, pPixelData, totalPitch, pImg);

		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
		}
		

		//memset(pImg, 600, m_bytesPerPixel*GetWidth()*GetHeight());
	}
	else
	{
		assert(!"Unhandled");
	}

	if (m_bytesPerPixel == 4 && GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
	{
		SetHasPremultipliedAlpha(true);
	}

	if (GetColorKeyType() != COLOR_KEY_NONE)
	{
		m_bUsesAlpha = true;
	}

	assert(GetWidth() && GetHeight());

	IncreaseMemCounter(dataSize);
	return true;
}


#define GL_RGBA8 0x8058
bool SoftSurface::LoadRTTexture(uint8 *pMem, int inputSize)
{
	inputSize = ImageSafety::NormalizeInputSize(inputSize);

	//the sizes in the two headers are checked against each other and the buffer before anything is copied
	const int headerBytes = (int)(sizeof(rttex_header) + sizeof(rttex_mip_header));
	if (inputSize < headerBytes)
	{
		LogError("Can't load rttex: the file is shorter than its header");
		return false;
	}

	//(copies, the file's bytes may not be aligned)
	rttex_header texHeader;
	rttex_mip_header mipSection;
	memcpy(&texHeader, pMem, sizeof(rttex_header));
	memcpy(&mipSection, pMem + sizeof(rttex_header), sizeof(rttex_mip_header));
	rttex_header *pTexHeader = &texHeader;
	rttex_mip_header *pMipSection = &mipSection;

	if (!ImageSafety::PixelBufferFits(pTexHeader->width, pTexHeader->height, 4)
		|| !ImageSafety::RangeFits(headerBytes, pMipSection->dataSize, inputSize))
	{
		LogError("Can't load rttex: bad size in its header");
		return false;
	}

	m_width = pTexHeader->width;
	m_height = pTexHeader->height;

	int bUsesAlpha = pTexHeader->bUsesAlpha != 0;
	int texType = pTexHeader->format;
	m_originalWidth = pTexHeader->originalWidth;
	m_originalHeight = pTexHeader->originalHeight;
	uint8 *pCurPos = pMem + sizeof(rttex_header);

#define GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG			0x8C00 //35840
#define GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG			0x8C03 //35843


	pCurPos += sizeof(rttex_mip_header);
	uint8 *pTextureData =  (uint8*)pCurPos ;

	//only load the first image, not the mipmaps, if we have any
	if (pTexHeader->format < GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG || pTexHeader->format > GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG) //doesn't look like a compressed texture
	{
		int colorType = GL_RGBA;
		if (!bUsesAlpha)
		{
			colorType = GL_RGB;
		}
		//			LogMsg("Loading surface: miplevel %d, internal color type:0x%02lX  colortype 0x%02lX, x%d y%d, format type: 0x%02lX", nMipLevel, colorTypeSource, colorType, pMipSection->width, pMipSection->height, pTexHeader->format );

		assert( (colorType == GL_RGBA || colorType == GL_RGB) && "We don't support anything other than RGB or RGBA at 8 bits per channel in SoftSurface rttex loading");

		m_bUsesAlpha = bUsesAlpha != 0;

		if (texType == RT_FORMAT_EMBEDDED_FILE)
		{
			//an rttex holds a jpg this way, never another rttex (which could go on holding the next one)
			if (pMipSection->dataSize < 8 || strncmp((char*)pTextureData, C_RTFILE_TEXTURE_HEADER, 6) == 0)
			{
				LogError("Can't load rttex: bad embedded file");
				m_width = m_height = 0;
				return false;
			}

			if (!LoadFileFromMemory(pTextureData, SoftSurface::COLOR_KEY_NONE, pMipSection->dataSize))
			{
				LogMsg("(Failed to load jpg in SoftSurface)");
				return false;
			}

		} else
		{

			eSurfaceType surfType = SURFACE_RGBA;
			
			if (colorType == GL_RGB)
			{
				surfType = SURFACE_RGB;
			}
			
			if (!Init(m_width, m_height, surfType, true)) return false;

			//copy image data
			//the header says how many bytes follow, the surface says how many it holds: never more than either
			const int surfaceBytes = m_width*m_height*GetBytesPerPixel();
			const int copyBytes = rt_min(pMipSection->dataSize, surfaceBytes);
			memcpy(m_pPixels, pTextureData, copyBytes);
			if (copyBytes < surfaceBytes) memset(m_pPixels + copyBytes, 0, surfaceBytes - copyBytes);
		}
	} else
	{
		LogError("SoftSurface can't decode PVR images");
		return false;
	}

	if (GetSurfaceType() == SURFACE_RGBA)
	{
		if (GetAutoPremultiplyAlpha() && !GetHasPremultipliedAlpha())
		{
			PreMultiplyAlpha();
			SetHasPremultipliedAlpha(true);
		}
	}

	return true;
}

bool SoftSurface::LoadFileFromMemory( uint8 *pMem, eColorKeyType colorKey, int inputSize, bool bAddAlphaChannelIfPadded, bool bApplyCheckerboardFix)
{
	
	Kill();
	SetColorKeyType(colorKey);

	if (!pMem || (inputSize > 0 && inputSize < 8))
	{
		//too short to tell what it is (the checks below read up to 8 bytes)
		LogError("Surface: Unknown file type");
		return false;
	}

	if (*((uint16*)pMem) == C_JPG_HEADER_MARKER)
	{
		//it's a jpg file.  Do we have the proper encoder?
#if defined(RT_JPG_SUPPORT)

		JPGSurfaceLoader loader;
		if (!loader.LoadFromMem(pMem, inputSize, this, bAddAlphaChannelIfPadded))
		{
			LogError("Error loading jpg from memory chunk");
			return false;
		}
		else
		{
			//LogMsg("Loaded jpg!");
			return true;
		}
#else
		LogError("Can't open .jpg files unless RT_JPG_SUPPORT is defined and");
		LogError("we're compiled with the LibJPeg files included. Check RTSimpleApp for an example of how to do this.");
		assert(!"Not compiled with jpg support! Need it to load this image...!");
		return false;
#endif

#ifdef RT_PNG_SUPPORT
	} else if (png_sig_cmp(pMem, 0, 8) == 0)
	{
		return LoadPNGTexture(pMem, inputSize, bApplyCheckerboardFix);
#endif
	} else if (strncmp((char*)pMem, "BM", 2) == 0)
	{
		//we've got a bitmap on our hands it looks like
		if (bApplyCheckerboardFix)
		{
			return LoadBMPTextureCheckerBoardFix(pMem, inputSize);
		}
		else
		{
			return LoadBMPTexture(pMem, inputSize);
		}
	} else if (strncmp((char*)pMem, C_RTFILE_TEXTURE_HEADER, 6) == 0)
	{
		return LoadRTTexture(pMem, inputSize);
	} else
	{
		LogError("Surface: Unknown file type");
		return false; 
	}

}

void SoftSurface::IncreaseMemCounter(int mem)
{
	assert(!m_memUsed);
	m_memUsed = mem;

#ifndef _CONSOLE
	GetBaseApp()->ModMemUsed(m_memUsed);
#endif
}


//Sets one decoded RLE pixel, if it's inside the image.  The stream says where its pixels go (line ends, jumps), so
//a position is only used after checking it.  Checked against the whole pixel buffer and not the row, because a row
//that runs long has always spilled into the start of the next one.
void SoftSurface::SetRLEPixel(long long x, long long y, uint8 paletteIndex, bool bCheckColorKey)
{
	if (x < 0 || y < 0) return;

	const long long pitch = GetPitch();
	const long long imageBytes = pitch * m_height;

	if (GetSurfaceType() == SURFACE_RGBA)
	{
		if (y * (long long)m_usedPitch + x * 4 + 4 > imageBytes) return;

		if (bCheckColorKey && paletteIndex == m_colorKeyPaletteIndex)
		{
			//transparent pixel
			SetPixel((int)x, (int)y, glColorBytes(0, 0, 0, 0));
		}
		else
		{
			SetPixel((int)x, (int)y, GetPalette()[paletteIndex]);
		}
	}
	else
	{
		assert(GetSurfaceType() != SURFACE_RGB);
		if (y * pitch + x + 1 > imageBytes) return;
		SetPixel((int)x, (int)y, paletteIndex);
	}
}

//based on source by Codehead 08/11/04 taken from http://gpwiki.org/index.php/LoadBMPCpp

//srcSize is how many bytes of pSrc may be read.  A stream that stops before its end marker gives the image as far
//as it got.
bool SoftSurface::RLE8BitDecompress(uint8 *pDst, uint8 *pSrc, int dstSize, int srcSize)
{
	unsigned char bOpCode,bVal;
	int iCount,iPos;
	
	iPos=0;

	long long x = 0;
	long long y = 0;

	bool bDone = false;

	while(!bDone)
	{
		// Stay on even bytes
		while(iPos%2)
		{
			iPos++;
		}

		if (iPos > srcSize - 2) break; //out of data

		bOpCode=pSrc[iPos];
		bVal=pSrc[iPos+1];
		iPos+=2;

		if(bOpCode>0) // Run mode, Repeat 'bVal' 'OpCode' times
		{
			for(iCount=0;iCount!=bOpCode;iCount++)
			{
				//unoptimized.. but this is done very rarely in Dink


				if (x >= m_width) //this should never happen but it does on one test bitmap.  I'm not sure why.  This stops it from crashing.  I can't see a visual problem, maybe something
					//to do with packing on this
				{
					x = 0;
					//y++; //don't do this...
				}

				SetRLEPixel(x, y, bVal, true);
				x++;

			}
		}
		else // Absolute Mode (Opcode=0), various options
		{
			switch(bVal)
			{
			case 0:  // EOL, no action
				x = 0;
				y++;
				break;

			case 1:  // EOF, STOP!
				bDone = true;
				break;

			case 2:  // Reposition, rare but allowed

				if (iPos > srcSize - 2)
				{
					bDone = true;
					break;
				}

				x += pSrc[iPos++];
				y += pSrc[iPos++];
				
				break;

			default: // Copy the next 'bVal' bytes directly to the image
				for(iCount=bVal;iCount!=0;iCount--)
				{
					//unoptimized.. but this is done very rarely in Dink

					if (iPos >= srcSize)
					{
						bDone = true;
						break;
					}

					//(this has always compared the position in the stream with the color key instead of the pixel, so
					//a pixel copied this way is only see-through by accident.  Left alone, images depend on how it looks.)
					if (GetSurfaceType() == SURFACE_RGBA && iPos == m_colorKeyPaletteIndex)
					{
						if (x >= 0 && y >= 0 && y * (long long)m_usedPitch + x * 4 + 4 <= (long long)GetPitch() * m_height)
						{
							SetPixel((int)x, (int)y, glColorBytes(0,0,0,0));
						}
					}
					else
					{
						SetRLEPixel(x, y, pSrc[iPos], false);
					}
					
					++iPos;
					x++;
				}
				break;
			}
		}
	}

	if (GetSurfaceType() == SURFACE_RGBA)
	{
		//flip surface
		FlipY();
	}

	return true;
}



void SoftSurface::PreMultiplyAlpha()
{


	assert(GetSurfaceType() == SURFACE_RGBA && "This doesn't make sense premuliplying something that has no alpha!");

	glColorBytes *pDestImage = (glColorBytes*)GetPointerToPixel(0, 0);

	//slower way that supports transparency
	for (int y=0; y < GetHeight(); y++)
	{
		for (int x=0; x < GetWidth(); x++)
		{

			pDestImage->r = (pDestImage->r*pDestImage->a)/255;
			pDestImage->g = (pDestImage->g*pDestImage->a)/255;
			pDestImage->b = (pDestImage->b*pDestImage->a)/255;
			pDestImage++;
		}
	}

}

void SoftSurface::LoadPaletteDataFromBMPMemory(uint8 *pPaletteData, int colors)
{
	glColorBytes colorKeyColor = GetColorKeyColor();
	SetUsesAlpha(false);

	//the count comes from a file, the palette doesn't grow
	if (colors < 0) colors = 0;
	if (colors > C_MAX_PALETTE_SIZE) colors = C_MAX_PALETTE_SIZE;

	m_paletteColors = colors;
	m_colorKeyPaletteIndex = -1;


	if (m_bForceBlackAndWhiteOnBmpPalettes)
	{
		//force black and white in index 255 and 0, Photoshop doesn't, but Windows' bitmap loader does
		m_palette[0] = glColorBytes(255, 255, 255, 255);
		m_palette[255] = glColorBytes(0, 0, 0, 255);
	}

	for (int i=0; i < colors; i++)
	{
		m_palette[i] = glColorBytes(pPaletteData[2],pPaletteData[1],pPaletteData[0], 255);

		if (GetColorKeyType() != COLOR_KEY_NONE)
		{
			if (m_palette[i].r == colorKeyColor.r && m_palette[i].g == colorKeyColor.g && m_palette[i].b == colorKeyColor.b)
			{
				m_palette[i] = glColorBytes(0,0,0,0); //transparent and black
				if (m_colorKeyPaletteIndex == -1) m_colorKeyPaletteIndex = i; //set the first instance of this color found as the "color key index"
			}	
		}

		pPaletteData += 4; //skip three bytes to the next set of colors.. oh, and 1 byte filler (?)
	}




	if (m_colorKeyPaletteIndex != -1)
	{
		SetUsesAlpha(true);
	}

	CheckDinkColorKey();

}


void SoftSurface::BlitRGBAFrom8Bit( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{
	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);

	int colorKey = pSrc->GetColorKeyPaletteIndex();

	glColorBytes transparent(0,0,0,0);

	bool bPerformPreMultAlpha = false;

	if (pSrc->GetAutoPremultiplyAlpha() && !pSrc->GetHasPremultipliedAlpha())
	{
		bPerformPreMultAlpha = true;
	}

	if ((pSrc->GetAutoPremultiplyAlpha() || pSrc->GetHasPremultipliedAlpha()))
	{
		m_bHasPremultipliedAlpha = true;
	}

	//if (!GetUsesAlpha())
	{
		for (int y=0; y < srcHeight; y++)
		{
			for (int x=0; x < srcWidth; x++)
			{
				if (colorKey != pSrcImage[x])
				{
					
					//don't actually have to do this, because 8 bit things don't have translucency
					/*
					if (bPerformPreMultAlpha)
					{
						c.r = (c.r*c.a)/255;
						c.g = (c.g*c.a)/255;
						c.b = (c.b*c.a)/255;
					}
					*/

					memcpy(pDestImage+x*m_bytesPerPixel, &pSrc->GetPalette()[pSrcImage[x]], 4);
				} else
				{
					//make it a transparent pixel
					//memcpy(pDestImage+x*m_bytesPerPixel, &transparent, 4);
				}
			}
			
			pDestImage += GetPitch();
			pSrcImage -= pSrc->GetPitch();
		} 
	}
	/*
	else
	{
			assert(!"You don't handle transparency here yet");

			
			//a slow way that works fine:

			glColorBytes p;
			for (int y=0; y < srcHeight; y++)
			{
			for (int x=0; x < srcWidth; x++)
			{
			p = pSrc->GetPixel(srcX+x, srcY+y);

			if (p.a > 0)
			{
			SetPixel(dstX+x,dstY+y, p);
			}
			}
			}
			
	} 
*/
}



void SoftSurface::BlitRGBAFromRGBA( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{

	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);

	if ((pSrc->GetAutoPremultiplyAlpha() || pSrc->GetHasPremultipliedAlpha()))
	{
		m_bHasPremultipliedAlpha = true;
	}

	if (!pSrc->GetUsesAlpha())
	{
		for (int y=0; y < srcHeight; y++)
		{
			memcpy(pDestImage, pSrcImage, srcWidth*m_bytesPerPixel);
			pDestImage += GetPitch();
			pSrcImage += pSrc->GetPitch();
		}
	} else
	{
	
		/*
		//if we need color keying here to work this would probably do it by replacing below:

		glColorBytes colorKey= GetColorKeyColor();
		bool bUsingColorKey = GetColorKeyType() != COLOR_KEY_NONE;

		for (int y=0; y < srcHeight; y++)
		{
		for (int x=0; x < srcWidth; x++)
		{
		if (pSrcImage[3] == 0 || (bUsingColorKey && colorKey.Compare(*(glColorBytes*)pSrcImage)))

		*/

		
		//slower way that supports transparency
		for (int y=0; y < srcHeight; y++)
		{
			for (int x=0; x < srcWidth; x++)
			{
				if (pSrcImage[3] == 0)
				{
					//blank!
				} else
				{
					if (pSrcImage[3] == 255)
					{
						//simple overwrite
						memcpy(pDestImage, pSrcImage, m_bytesPerPixel);
					}
					else
					{
						static float srcAlpha;
						static float destAlpha;

						//complex mix
						srcAlpha = (float)pSrcImage[3] / 255.0f;
						destAlpha = (float)pDestImage[3] / 255.0f;

						static float c;
						destAlpha -= srcAlpha;

						//OPTIMIZE: This could be sped up a lot...
						static float tempDest;
						static float tempSrc;

						for (int i = 0; i < 4; i++)
						{
							tempDest = ((float)pDestImage[i] / 255.0f) * destAlpha;
							tempSrc = ((float)pSrcImage[i] / 255.0f) * srcAlpha;
							c = ((float)pDestImage[i] / 255.0f) * destAlpha + ((float)pSrcImage[i] / 255.0f) * srcAlpha;
							if (c > 1.0f) c = 1.0f;
							pDestImage[i] = (uint8)(c * 255.0f);
						}
					}
				
				}
				
				pDestImage +=m_bytesPerPixel;
				pSrcImage += m_bytesPerPixel;
			}
			pDestImage += GetPitch()-(srcWidth*m_bytesPerPixel);
			pSrcImage += pSrc->GetPitch()-(srcWidth*m_bytesPerPixel);
		}
	}
}


void SoftSurface::BlitRGBFromRGBA( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{

	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);

	int bytesPerPixelSource = pSrc->GetBytesPerPixel();

	for (int y=0; y < srcHeight; y++)
	{
		for (int x=0; x < srcWidth; x++)
		{
			//TODO: Add merges that take alpha into account?
			/*
			if (pSrcImage[3] == 0)
			{
				//blank!
			} else*/
			{
			//	glColorBytes converted(pSrcImage[0], pSrcImage[1], pSrcImage[2], pSrcImage[3]);
				memcpy(pDestImage, pSrcImage, m_bytesPerPixel);
			}

			pDestImage +=m_bytesPerPixel;
			pSrcImage += bytesPerPixelSource;
		}
		pDestImage += GetPitch()-(srcWidth*m_bytesPerPixel);
		pSrcImage += pSrc->GetPitch()-(srcWidth*bytesPerPixelSource);
	}

}


void SoftSurface::BlitRGBAFromRGB(int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/)
{
	//uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	//uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);
	//int bytesPerPixelSource = pSrc->GetBytesPerPixel();

	for (int y = 0; y < srcHeight; y++)
	{
		for (int x = 0; x < srcWidth; x++)
		{
			this->SetPixel(x, y, pSrc->GetPixel(x, y));
		}
		
	}

}

void SoftSurface::BlitRGBFromRGB( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{

	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);

	for (int y=0; y < srcHeight; y++)
	{
		memcpy(pDestImage, pSrcImage, srcWidth*m_bytesPerPixel);
		pDestImage += GetPitch();
		pSrcImage += pSrc->GetPitch();
	}
}

int SoftSurface::RGBAToPalette(const glColorBytes &color)
{
	assert(GetSurfaceType() == SURFACE_PALETTE_8BIT);

	for (int i=0; i < m_paletteColors; i++)
	{
		if (m_palette[i].Compare(color))
		{
			return i;
		}
	}

	return 0; //unknown color and we don't care enough to find the closest one

}

void SoftSurface::Blit8BitFromRGBA( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{

	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	glColorBytes *pSrcImage = (glColorBytes*)pSrc->GetPointerToPixel(srcX, srcY);

		for (int y=0; y < srcHeight; y++)
		{
			for (int x=0; x < srcWidth; x++)
			{
				pDestImage[x] = RGBAToPalette(pSrcImage[x]);
			}

			pDestImage -= GetPitch();
			pSrcImage += srcWidth;
		} 
}


void SoftSurface::Blit8BitFrom8Bit( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{

	uint8 *pDestImage = GetPointerToPixel(dstX, dstY);
	uint8 *pSrcImage = pSrc->GetPointerToPixel(srcX, srcY);

	if ((pSrc->GetAutoPremultiplyAlpha()))
	{
		SetAutoPremultiplyAlpha(true);
	}

	if (pSrc->GetUsesAlpha())
	{
		int colorKeyPaletteIndex = pSrc->GetColorKeyPaletteIndex();

		for (int y=0; y < srcHeight; y++)
		{
			for (int x=0; x < srcWidth; x++)
			{
				if (pSrcImage[x] != colorKeyPaletteIndex)
				{
					pDestImage[x] = pSrcImage[x];
				}
			}

			pDestImage -= GetPitch();
			pSrcImage -= pSrc->GetPitch();
		}

	} else
	{
	for (int y=0; y < srcHeight; y++)
		{
			memcpy(pDestImage, pSrcImage, srcWidth);
			pDestImage -= GetPitch();
			pSrcImage -= pSrc->GetPitch();
		}
	}
}



void SoftSurface::FlipRedAndBlue()
{


	if (GetSurfaceType() == SURFACE_RGBA)
	{
		int *pSrcImage = (int*)GetPointerToPixel(0, 0);
		for (int y = 0; y < GetHeight(); y++)
		{
			for (int x = 0; x < GetWidth(); x++)
			{

				pSrcImage[x] = ((pSrcImage[x] & 0xff00ff00) |
					(pSrcImage[x] & 0xff) << 16) |
					(pSrcImage[x] & 0xff0000) >> 16;
			}
			pSrcImage += GetWidth();
		}
	}
	else
	{
		uint8 *pSrcImage = (uint8*)GetPointerToPixel(0, 0);
		uint8 tempRed;

		for (int y = 0; y < GetHeight(); y++)
		{
			for (int x = 0; x < GetWidth(); x++)
			{
				tempRed = pSrcImage[0];

				pSrcImage[0] = pSrcImage[2];
				pSrcImage[2] = tempRed;
				pSrcImage += 3;
			}
		}

	}
}



void SoftSurface::RemoveTrueBlack(uint8 minimumLuma)
{
	if (GetSurfaceType() == SURFACE_RGBA)
	{
		assert(!"Add this!");
	}
	else
	{
		uint8 *pSrcImage = (uint8*)GetPointerToPixel(0, 0);
	
		for (int y = 0; y < GetHeight(); y++)
		{
			for (int x = 0; x < GetWidth(); x++)
			{

				pSrcImage[0] = rt_max(minimumLuma, pSrcImage[0]);
				pSrcImage[1] = rt_max(minimumLuma, pSrcImage[1]);
				pSrcImage[2] = rt_max(minimumLuma, pSrcImage[2]);

				/*

				if (pSrcImage[0] < minimumLuma && pSrcImage[1] < minimumLuma && pSrcImage[2] < minimumLuma)
				{
					//yeah, make sure it's not close to pure black, otherwise it could throw off luma keying
					pSrcImage[0] = minimumLuma;
					pSrcImage[1] = minimumLuma;
					pSrcImage[2] = minimumLuma;
				}
				*/


				pSrcImage += 3;
			}
		}

	}
}

void SoftSurface::FlipX() 
{
	if (m_surfaceType == SURFACE_NONE) return;

	const int width = GetWidth();
	const int height = GetHeight();
	const int bpp = GetBytesPerPixel(); // Bytes per pixel
	uint8* pTmp = new uint8[bpp];

	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width / 2; x++)
		{
			// Pointers to the pixels that will be swapped
			uint8* pixel1 = GetPointerToPixel(x, y);
			uint8* pixel2 = GetPointerToPixel(width - 1 - x, y);

			// Swap the pixels
			memcpy(pTmp, pixel1, bpp);
			memcpy(pixel1, pixel2, bpp);
			memcpy(pixel2, pTmp, bpp);
		}
	}

	delete[] pTmp;
}

void SoftSurface::FlipY()
{
	if (m_surfaceType == SURFACE_NONE) return;

	uint8 *pData = GetPixelData();
	uint8 *pDataReverse;
	uint8 *pTmp = new uint8[GetPitch()];
	
	const int pitch = GetPitch();

	for (int y=0; y < GetHeight()/2; y++)
	{
		pDataReverse = GetPointerToPixel(0, (GetHeight()-1)-y);
		memcpy(pTmp, pData, pitch);
		memcpy(pData, pDataReverse, pitch);
		memcpy(pDataReverse, pTmp, pitch);
		pData += pitch;
	}
	delete [] pTmp;
}



#ifndef _CONSOLE
void SoftSurface::BlitFromScreen(int dstX, int dstY, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/)
{
	//LogMsg("Blitting from screen");
	
	SoftSurface temp;

	if (GetBaseApp()->GetManualRotationMode() && InLandscapeGUIMode())
	{
		swap(srcWidth, srcHeight);
	}

	if (!temp.Init(srcWidth, srcHeight, SURFACE_RGBA))
	{
		assert(!"Low mem");
		return;
	}
	
	glReadPixels(srcX, srcY, srcWidth, srcHeight, GL_RGBA, GL_UNSIGNED_BYTE, temp.GetPixelData());
	temp.SetUsesAlpha(false);
	CHECK_GL_ERROR();
	//temp.FillColor(glColorBytes(255,0,0,255));
	
	Blit(dstX, GetHeight()-srcHeight, &temp);
	//FlipY();
	SetUsesAlpha(false);
}


//Noticed a bug and fixed it, but afraid to change the old one in case a game relied upon the incorrect behavior
void SoftSurface::BlitFromScreenFixed(int dstX, int dstY, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/)
{
	//LogMsg("Blitting from screen");
	if (dstX >= GetWidth() || dstY >= GetHeight()) return;

	if (dstX+srcWidth > GetWidth())
	{
		//too much to blit
		srcWidth = GetWidth()-dstX;
	}
	if (dstY+srcHeight > GetHeight())
	{
		//too much to blit
		srcHeight = GetHeight()-dstY;
	}




	SoftSurface temp;

	if (GetBaseApp()->GetManualRotationMode() && InLandscapeGUIMode())
	{
		swap(srcWidth, srcHeight);
	}

	if (!temp.Init(srcWidth, srcHeight, SURFACE_RGBA))
	{
		assert(!"Low mem");
		return;
	}

	//fix
	srcY = GetScreenSizeY()-srcHeight;

	glReadPixels(srcX, srcY, srcWidth, srcHeight, GL_RGBA, GL_UNSIGNED_BYTE, temp.GetPixelData());
	temp.SetUsesAlpha(false);
	CHECK_GL_ERROR();
	//temp.FillColor(glColorBytes(255,0,0,255));

	Blit(dstX, (GetHeight()-srcHeight)-dstY, &temp);
	//FlipY();
	SetUsesAlpha(false);
}
#endif

void SoftSurface::Blit( int dstX, int dstY, SoftSurface *pSrc, int srcX /*= 0*/, int srcY /*= 0*/, int srcWidth /*= 0*/, int srcHeight /*= 0*/ )
{
	if (srcWidth == 0) srcWidth = pSrc->GetWidth();
	if (srcHeight == 0) srcHeight  = pSrc->GetHeight();

	if (srcX < 0)
	{
		//starts left of the source image, skip the part that isn't there
		srcWidth += srcX;
		dstX -= srcX;
		srcX = 0;
	}

	if (srcY < 0)
	{
		srcHeight += srcY;
		dstY -= srcY;
		srcY = 0;
	}

	if (dstY < 0)
	{
		//it's out of bounds above the screen.. move it
		srcHeight += dstY;
		srcY -= dstY;
		dstY = 0;
	}

	if (dstX < 0)
	{
		//it's out of bounds to the left of the screen, move it
		srcWidth += dstX;
		srcX -= dstX;
		dstX = 0;
	}

	//truncate to our size
	srcWidth = rt_min(GetWidth()-dstX, srcWidth);
	srcHeight = rt_min(GetHeight()-dstY, srcHeight);

	if (srcY + srcHeight > pSrc->GetHeight())
	{
		//this is invalid, we're trying to draw more than what exists.  Truncate it
		srcHeight = pSrc->GetHeight() - srcY;
		if (srcHeight <= 0)
		{
			//well, nope.  And zero height means abort completely
			return;
		}

	}

	if (srcX + srcWidth > pSrc->GetWidth())
	{
		//this is invalid, we're trying to draw more than what exists.  Truncate it
		srcWidth = pSrc->GetWidth() - srcX;
		if (srcWidth <= 0)
		{
			//well, nope.  Zero width means abort completely
			return;
		}

	}

	
	//nothing left to draw (it's entirely off one of our edges, or the area asked for was empty)
	if (srcWidth <= 0 || srcHeight <= 0) return;

	SetModified(true);
	
	if (GetSurfaceType() == SURFACE_RGBA)
	{
		if (pSrc->GetSurfaceType() == SURFACE_PALETTE_8BIT)
		{
			BlitRGBAFrom8Bit(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		}
		
		if (pSrc->GetSurfaceType() == SURFACE_RGBA)
		{
			BlitRGBAFromRGBA(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		}
		if (pSrc->GetSurfaceType() == SURFACE_RGB)
		{
			BlitRGBAFromRGB(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		}
	} else if (GetSurfaceType() == SURFACE_PALETTE_8BIT)
	{
		if (pSrc->GetSurfaceType() == SURFACE_PALETTE_8BIT)
		{
			Blit8BitFrom8Bit(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		}

		if (pSrc->GetSurfaceType() == SURFACE_RGBA)
		{
			Blit8BitFromRGBA(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		}
	} else if (GetSurfaceType() == SURFACE_RGB)
	{
		
		if (pSrc->GetSurfaceType() == SURFACE_RGBA)
		{
			BlitRGBFromRGBA(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
			return;
		} else
			if (pSrc->GetSurfaceType() == SURFACE_RGB)
			{
				BlitRGBFromRGB(dstX, dstY, pSrc, srcX, srcY, srcWidth, srcHeight);
				return;
			}
	}

	assert(!"We don't handle this combination of surface types yet... SETTTTHHHHH!");

}

#ifndef _CONSOLE
Surface * SoftSurface::CreateGLTexture()
{
	Surface *pSurf = new Surface;
	if (!pSurf) return pSurf;
	pSurf->SetTextureType(Surface::TYPE_GUI);
	pSurf->InitBlankSurface(GetWidth(),GetHeight());
	//pSurf->FillColor(glColorBytes(0,0,0,0));
	//pSurf->SetBlendingMode(Surface::BLENDING_PREMULTIPLIED_ALPHA);

	UpdateGLTexture(pSurf);
	return pSurf;
}

void SoftSurface::UpdateGLTexture(Surface *pSurf)
{
	
	if (GetSurfaceType() == SURFACE_PALETTE_8BIT)
	{
		SoftSurface s;
		//do slow conversion first
		s.Init(GetWidth(), GetHeight(), SoftSurface::SURFACE_RGBA);
		s.Blit(0, 0, this);
		s.FlipY();
		//put it on the GL surface
		pSurf->UpdateSurfaceRect(rtRect(0, 0, s.GetWidth(), s.GetHeight()), s.GetPixelData());

		if (s.GetHasPremultipliedAlpha())
		{
			pSurf->SetBlendingMode(Surface::BLENDING_PREMULTIPLIED_ALPHA);
		}

	}
	else
	{
		//put it on the GL surface
		//FlipY();
		pSurf->UpdateSurfaceRect(rtRect(0, 0, GetWidth(), GetHeight()), GetPixelData());
		//FlipY();
		if (GetHasPremultipliedAlpha())
		{
			pSurf->SetBlendingMode(Surface::BLENDING_PREMULTIPLIED_ALPHA);
		}
		else
		{
			//pSurf->SetBlendingMode(Surface::BLENDING_NORMAL);

		}
	}

	pSurf->SetUsesAlpha(GetUsesAlpha());
	
}

#endif

bool SoftSurface::IsPaletteTheSame( glColorBytes *palette, int colorCount)
{
	if (m_paletteColors != colorCount) return false;

	for (int i=0; i < m_paletteColors; i++)
	{
		if ( !m_palette[i].Compare(palette[i]) ) return false;
	}
	return true;
}

void SoftSurface::WriteRawDataOut(string fileName)
{
	FILE *fp = fopen(fileName.c_str(), "wb");
	if (!fp)
	{
		LogError("Can't open file %s for writing", fileName.c_str());
		return;
	}

	fwrite(GetPixelData(), m_width*m_height*m_bytesPerPixel, 1, fp);
	fclose(fp);
}

void SoftSurface::Rotate90Degrees( bool bRotateLeft )
{
	
	assert(m_pPixels && "Uh... no image is loaded");
	assert(!m_pitchOffset && "The pitch has dead pixel space in it (loaded a .bmp?).. this func won't work right..");

	//create new buffer the same size (memory-wise) as our current one
	int dataSize = m_width*m_height*m_bytesPerPixel;
	uint8 *pTemp = new uint8[dataSize];

	int targetWidth = m_height;
	int targetHeight = m_width; //flip those around
	int targetPitch = targetWidth*m_bytesPerPixel;

	//step through our current data pixel by pixel, from the top left, reading horizontally
	for (int y=0; y < m_height; y++)
	{
		for (int x=0; x < m_width; x++)
		{
			if (bRotateLeft)
			{
				memcpy(&pTemp[ (( (targetHeight-1)-x) *targetPitch) +y*m_bytesPerPixel ],  &m_pPixels[ (y*m_usedPitch ) + x*m_bytesPerPixel], m_bytesPerPixel);
			} else
			{
				memcpy(&pTemp[ (x*targetPitch) +( (targetWidth-1)-y) *m_bytesPerPixel ],  &m_pPixels[ (y*m_usedPitch ) + x*m_bytesPerPixel], m_bytesPerPixel);
			}

			//test
			//unsigned int color = MAKE_RGBA(255,0,0,255);
			//memcpy(&pTemp[ (( (targetHeight-1)-x) *targetPitch) +y*m_bytesPerPixel ], &color, m_bytesPerPixel);
		}
	}
	
	//switch to using the new surface we just made

	SAFE_DELETE_ARRAY(m_pPixels);
	m_pPixels = pTemp;
	swap(m_width, m_height);
	swap(m_originalHeight, m_originalWidth);
	m_usedPitch = targetPitch;
}


BMPImageHeader SoftSurface::BuildBitmapHeader8bit()
{
	BMPImageHeader bmpImageInfo;

	memset(&bmpImageInfo, 0, sizeof(BMPImageHeader));

	assert(sizeof(BMPImageHeader) == 40);

	bmpImageInfo.Size = sizeof(BMPImageHeader);
	bmpImageInfo.Width = m_width;
	// For BMP files, the height is positive for bottom-up DIBs and negative for top-down DIBs.
	bmpImageInfo.Height = -m_height;
	bmpImageInfo.Planes = 1;
	bmpImageInfo.BitCount = 8; // 8 bits for a palette-based image
	bmpImageInfo.Compression = BMP_COMPRESSION_NONE;
	bmpImageInfo.ImageSize = ((m_width + 3) & ~3) * m_height; // Row size is padded to a multiple of 4 bytes
	bmpImageInfo.XPixels = 0; // Resolution can be set to 0 if not important
	bmpImageInfo.YPixels = 0;
	bmpImageInfo.ColorsUsed = 256; // Number of colors in the palette
	bmpImageInfo.ColorsImportant = 0; // All colors are important

	return bmpImageInfo;
}


BMPImageHeader SoftSurface::BuildBitmapHeader()
{
	BMPImageHeader bmpImageInfo;

	memset(&bmpImageInfo, 0, sizeof(BMPImageHeader));

	assert(sizeof(BMPImageHeader) == 40);

	bmpImageInfo.Size = sizeof(BMPImageHeader);
	bmpImageInfo.Width = m_width;
	bmpImageInfo.Height = m_height;
	bmpImageInfo.BitCount = m_bytesPerPixel * 8;
	bmpImageInfo.Planes = 1;
	bmpImageInfo.Compression = BMP_COMPRESSION_NONE;

	return bmpImageInfo;
}

#ifdef RT_PNG_SUPPORT
struct PNGMemoryBuffer {
	uint8* data;
	size_t size;
	size_t capacity;
};

static void WriteDataToMemory(png_structp png_ptr, png_bytep data, png_size_t length)
{
	PNGMemoryBuffer* p = (PNGMemoryBuffer*)png_get_io_ptr(png_ptr);
	size_t new_size = p->size + length;
	if (new_size > p->capacity) {
		size_t new_capacity = new_size + 1024;
		uint8* new_data = new uint8[new_capacity];
		if (p->data) {
			memcpy(new_data, p->data, p->size);
			delete[] p->data;
		}
		p->data = new_data;
		p->capacity = new_capacity;
	}
	memcpy(p->data + p->size, data, length);
	p->size += length;
}
#endif

uint8* SoftSurface::WritePNGToMemory(int compressionLevel, int& outSize)
{
#ifdef RT_PNG_SUPPORT
	// Initialize memory buffer
	PNGMemoryBuffer memBuf = { nullptr, 0, 0 };

	// Initialize write structure
	png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (!png_ptr) {
		LogError("Could not create PNG write structure");
		return nullptr;
	}
	// Initialize info structure
	png_infop info_ptr = png_create_info_struct(png_ptr);
	if (!info_ptr) {
		LogError("Could not create PNG info structure");
		png_destroy_write_struct(&png_ptr, NULL);
		return nullptr;
	}
	// Setup exception handling
	if (setjmp(png_jmpbuf(png_ptr))) {
		LogError("Error during PNG creation");
		png_destroy_write_struct(&png_ptr, &info_ptr);
		if (memBuf.data)
			delete[] memBuf.data;
		return nullptr;
	}
	// Set custom write function
	png_set_write_fn(png_ptr, &memBuf, WriteDataToMemory, NULL);
	png_set_compression_level(png_ptr, compressionLevel);
	// Write header
	int bit_depth = 8;
	int color_type;
	switch (m_surfaceType) {
	case SURFACE_RGBA:
		color_type = PNG_COLOR_TYPE_RGB_ALPHA;
		break;
	case SURFACE_RGB:
		color_type = PNG_COLOR_TYPE_RGB;
		break;
	case SURFACE_PALETTE_8BIT:
		color_type = PNG_COLOR_TYPE_PALETTE;
		break;
	default:
		LogError("Unsupported surface type for PNG writing");
		png_destroy_write_struct(&png_ptr, &info_ptr);
		if (memBuf.data)
			delete[] memBuf.data;
		return nullptr;
	}
	png_set_IHDR(png_ptr, info_ptr, m_width, m_height,
		bit_depth, color_type, PNG_INTERLACE_NONE,
		PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
	// Write palette if needed
	if (m_surfaceType == SURFACE_PALETTE_8BIT) {
		png_color palette[256];
		for (int i = 0; i < m_paletteColors; i++) {
			palette[i].red = m_palette[i].r;
			palette[i].green = m_palette[i].g;
			palette[i].blue = m_palette[i].b;
		}
		png_set_PLTE(png_ptr, info_ptr, palette, m_paletteColors);
		// If we have transparency in our palette
		if (GetUsesAlpha()) {
			png_byte trans[256];
			for (int i = 0; i < m_paletteColors; i++) {
				trans[i] = m_palette[i].a;
			}
			png_set_tRNS(png_ptr, info_ptr, trans, m_paletteColors, NULL);
		}
	}
	png_write_info(png_ptr, info_ptr);
	// Allocate memory for row pointers
	png_bytep* row_pointers = new png_bytep[m_height];
	// Set up row pointers based on surface type
	for (int y = 0; y < m_height; y++) {
		row_pointers[y] = m_pPixels + y * GetPitch();
	}
	// If RGB/RGBA, we might need to swap BGR to RGB
	if (m_surfaceType == SURFACE_RGB || m_surfaceType == SURFACE_RGBA) {
		//not needed
		//png_set_bgr(png_ptr);
	}
	// Write image data
	png_write_image(png_ptr, row_pointers);
	// Cleanup
	png_write_end(png_ptr, info_ptr);
	delete[] row_pointers;
	png_destroy_write_struct(&png_ptr, &info_ptr);
	// Prepare the output buffer
	uint8* result = new uint8[memBuf.size];
	memcpy(result, memBuf.data, memBuf.size);
	outSize = (int)memBuf.size;
	// Clean up memory buffer
	delete[] memBuf.data;
	return (uint8*)result;
#else
	LogError("PNG support not compiled in! Define RT_PNG_SUPPORT to enable PNG writing.");
	return nullptr;
#endif
}


void SoftSurface::WritePNGOut(string fileName, int compressionLevel)
{
#ifdef RT_PNG_SUPPORT
	int pngSize = 0;
	uint8* pngData = WritePNGToMemory(compressionLevel, pngSize);
	if (!pngData) {
		LogError("Failed to write PNG data to memory");
		return;
	}

	FILE* fp = fopen(fileName.c_str(), "wb");
	if (!fp) {
		LogError("Unable to open %s for writing", fileName.c_str());
		delete[] pngData;
		return;
	}

	fwrite(pngData, 1, pngSize, fp);
	fclose(fp);

	// Clean up
	delete[] pngData;
#else
	LogError("PNG support not compiled in! Define RT_PNG_SUPPORT to enable PNG writing.");
#endif
}

void SoftSurface::WriteBMPOut(string fileName)
{

	if (GetSurfaceType() == SURFACE_PALETTE_8BIT)
	{
		FILE* fp = fopen(fileName.c_str(), "wb");
		if (!fp)
		{
			LogError("Unable to open %s for writing", fileName.c_str());
			return;
		}

		// BMP file header
		const char* fileHeader = "BM";
		fwrite(fileHeader, 2, 1, fp);

		const int paletteSize = 256; // 8-bit BMP uses 256 colors
		const int paletteSectionSize = paletteSize * 4; // Each entry is 4 bytes

		BMPImageHeader bmpImageInfo = BuildBitmapHeader8bit();
	

		// Calculate file size and data offset
		int rowSize = (m_width + 3) & ~3; // Rows are padded to the nearest 32 bits
		int pixelDataSize = rowSize * m_height;
		int fileSize = 14 + sizeof(BMPImageHeader) + paletteSectionSize + pixelDataSize;
		int pixelDataOffset = 14 + sizeof(BMPImageHeader) + paletteSectionSize;

		// Write BMP file size and pixel data offset
		fwrite(&fileSize, 4, 1, fp);
		unsigned int temp = 0;
		fwrite(&temp, 4, 1, fp); // Reserved
		fwrite(&pixelDataOffset, 4, 1, fp);

		// Write image header
		fwrite(&bmpImageInfo, sizeof(BMPImageHeader), 1, fp);

		// Write palette in BGR format
		for (int i = 0; i < paletteSize; i++)
		{
			// Assuming m_palette[i] is an array or struct where
			// m_palette[i].r, m_palette[i].g, m_palette[i].b access the red, green, and blue color components respectively
			uint8 bgr[4] = { m_palette[i].b, m_palette[i].g, m_palette[i].r, 0 }; // BGR with padding byte
			fwrite(bgr, 4, 1, fp);
		}

		// Write pixel data
		for (int y = m_height - 1; y >= 0; y--) // BMP format starts at the bottom row
		{
			for (int x = 0; x < m_width; x++)
			{
				//fwrite(&m_pPixels[y * m_width + x], 1, 1, fp); // Write one pixel (indexed color)
				uint8 index = m_pPixels[y * m_width + x];
				fwrite(&index, 1, 1, fp); // Write one pixel (indexed color)
			}
			// Row padding
			for (int j = m_width; j < rowSize; j++)
			{
				char padding = 0;
				fwrite(&padding, 1, 1, fp);
			}
		}

		fclose(fp);
		return;
	}



	if (GetSurfaceType() != SURFACE_RGB && GetSurfaceType() != SURFACE_RGBA)
	{
		LogError("Can only save bmps for RGB and RGBA formats, not 8 bit stuff.");
		return;
	}

	//assert(sizeof(BMPFileHeader) == 14); //fails.. but instead of figuring out the packing commands for each os, I'll work around it
	
	//write it
	FILE *fp = fopen(fileName.c_str(), "wb");
	if (!fp)
	{
		LogError("Unable to open %s for writing", fileName.c_str());
		return;
	}

	const char *fileHeader="BM";
	fwrite(fileHeader, 2, 1, fp);
	unsigned int temp = 0;
	fwrite(&temp, 4, 1, fp);
	fwrite(&temp, 4, 1, fp);
	temp = 14+sizeof(BMPImageHeader);
	fwrite(&temp, 4, 1, fp);

	BMPImageHeader bmpImageInfo = BuildBitmapHeader();
	fwrite(&bmpImageInfo, sizeof(BMPImageHeader), 1, fp);

	//now write the data

	int totalPitch = m_width*m_bytesPerPixel;
	int imagePitch = totalPitch;

	while (totalPitch%4 != 0) totalPitch++;

	for (int y=0; y < m_height; y++)
	{
		for (int x=0; x < m_width; x++)
		{
			uint8 *pSrc = &m_pPixels[y*imagePitch+x*m_bytesPerPixel];
			
			if (m_bytesPerPixel == 4)
			{
				glColorBytes converted(pSrc[2], pSrc[1], pSrc[0], pSrc[3]);
				fwrite(&converted, 4, 1, fp);
			} else
			{
				fwrite(&pSrc[2], 1, 1, fp);
				fwrite(&pSrc[1], 1, 1, fp);
				fwrite(&pSrc[0], 1, 1, fp);

			}

			if (x == m_width-1)
			{
				//writing padding if needed
				for (int j=0; j < (totalPitch-imagePitch); j++)
				{
					char crap = 0;
					fwrite(&crap, 1, 1, fp);
				}
			}

		}
	}
	fclose(fp);

}

void SoftSurface::FillAlphaBit( unsigned char alpha )
{
	
	if (GetSurfaceType() != SURFACE_RGBA)
	{
		assert(!"This would only work on rgba surfaces, naturally");
		return;
	}

	glColorBytes *pSrcImage = (glColorBytes*)GetPointerToPixel(0, 0);

	for (int y=0; y < GetHeight(); y++)
	{
		for (int x=0; x < GetWidth(); x++)
		{
			(pSrcImage[x]).a = alpha;
		}
		pSrcImage += GetWidth();
	} 
}

void SoftSurface::Scale( int newX, int newY )
{
	assert(m_pPixels && "Uh... no image is loaded");
	assert(!m_pitchOffset && "The pitch has dead pixel space in it (loaded a .bmp?).. this func won't work right..");

	//create new buffer the same size (memory-wise) as our current one
	int dataSize = newX*newY*m_bytesPerPixel;
	uint8 *pTemp = new uint8[dataSize];

	int targetWidth = newX;
	int targetHeight = newY;
	int targetPitch = targetWidth*m_bytesPerPixel;
	float ratioX = (float)m_width/(float)targetWidth;
	float ratioY = (float)m_height/(float)targetHeight;
	
	//step through our current data pixel by pixel, from the top left, reading horizontally
	for (int y=0; y < targetHeight; y++)
	{
		for (int x=0; x < targetWidth; x++)
		{
			memcpy(&pTemp[ (y*targetPitch) + x*m_bytesPerPixel ],  GetPointerToPixel((int)(x*ratioX), (int)(y*ratioY)), m_bytesPerPixel);
		}
	}

	//switch to using the new surface we just made

	SAFE_DELETE_ARRAY(m_pPixels);
	m_pPixels = pTemp;
	m_usedPitch = targetPitch;
	m_width = targetWidth;
	m_height = targetHeight;
	
	int oldMem = m_memUsed;
	m_memUsed = m_width*m_height*m_bytesPerPixel;

#ifndef _CONSOLE
	GetBaseApp()->ModMemUsed(m_memUsed - oldMem); //adjust for our memory counter
#endif

}

float SoftSurface::GetAverageLumaFromRect(const CL_Vec2i vAreaPos, const CL_Vec2i vAreaSize)
{

	assert(vAreaPos.x >= 0 && vAreaPos.y >= 0 && vAreaPos.x < GetWidth() && vAreaPos.y < GetHeight() && "Starting point isn't in the bitmap?");
	assert(vAreaSize.x >= 1 && vAreaSize.y >= 1 && "Can't ask for an area this small");
	assert(vAreaPos.x + vAreaSize.x < GetWidth() && "Area too wide");
	assert(vAreaPos.y + vAreaSize.y < GetHeight() && "Area too tall");

	float totalLuma = 0;

	int pixelsToLookAt = vAreaSize.x * vAreaSize.y;

	glColorBytes glColor;

	for (int y = vAreaPos.y; y < vAreaPos.y + vAreaSize.y; y++)
	{
		for (int x = vAreaPos.x; x < vAreaPos.x + vAreaSize.x; x++)
		{
			glColor = GetPixel(x, y);

			totalLuma += (0.299f* ((float)glColor.r/255.0f) + 0.587f*((float)glColor.g / 255.0f) + 0.114f*((float)glColor.b / 255.0f)) *((float)glColor.a / 255.0f);
		
		}
	}
	return totalLuma/pixelsToLookAt;
}


float SoftSurface::GetAverageComplexityFromRect(const CL_Vec2i vAreaPos, const CL_Vec2i vAreaSize)
{

	assert(vAreaPos.x >= 0 && vAreaPos.y >= 0 && vAreaPos.x < GetWidth() && vAreaPos.y < GetHeight() && "Starting point isn't in the bitmap?");
	assert(vAreaSize.x >= 1 && vAreaSize.y >= 1 && "Can't ask for an area this small");
	assert(vAreaPos.x + vAreaSize.x < GetWidth() && "Area too wide");
	assert(vAreaPos.y + vAreaSize.y < GetHeight() && "Area too tall");

	long totalComplexity = 0;

	long pixelsToLookAt = vAreaSize.x * vAreaSize.y;

	glColorBytes glColor;
	glColorBytes glColorLast;

	for (int y = vAreaPos.y; y < vAreaPos.y + vAreaSize.y; y++)
	{
		for (int x = vAreaPos.x; x < vAreaPos.x + vAreaSize.x; x++)
		{
			
			glColor = GetPixel(x, y);

			if (y == vAreaPos.y && x == vAreaPos.x)
			{
				//special case, ignore this one
				glColorLast = glColor;
				//break;
			}

			totalComplexity += abs((glColor.r - glColorLast.r));
			totalComplexity += abs((glColor.g - glColorLast.g));
			totalComplexity += abs((glColor.b - glColorLast.b));
			totalComplexity += abs((glColor.a - glColorLast.a));

			

			glColorLast = glColor;
		}
	}
	return (float)((double)totalComplexity / (double)pixelsToLookAt);
}
