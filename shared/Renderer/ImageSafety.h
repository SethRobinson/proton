//  ***************************************************************
//  ImageSafety - Creation date: 12/18/2026
//  -------------------------------------------------------------
//  Robinson Technologies Copyright (C) 2026 - All Rights Reserved
//
//  ***************************************************************

//Checks SoftSurface and JPGSurfaceLoader make on an image file before they
//decode it.  Whatever is in an image file is input: a header can claim any
//width, height, palette size or data offset, and the loaders used to believe
//it.  Everything here works from the bytes and the number of them alone, so it
//builds without the engine (tests/image_safety.cpp uses it that way).
//
//Rule for anything added here: check first, read or allocate after.

#ifndef ImageSafety_h__
#define ImageSafety_h__

namespace ImageSafety
{
	//what a loader is given when the caller doesn't know how big its buffer is (an old caller with data built into
	//the app).  The sizes inside the file are still checked against each other then, just not against the buffer.
	const int C_SIZE_UNKNOWN = 0x7FFFFFFF;

	const int C_BMP_FILE_HEADER_SIZE = 14;
	const int C_BMP_INFO_HEADER_SIZE = 40;
	const int C_BMP_MAX_PALETTE_COLORS = 256;

	inline int NormalizeInputSize(int inputSize)
	{
		return inputSize > 0 ? inputSize : C_SIZE_UNKNOWN;
	}

	inline unsigned int ReadLE16(const unsigned char *p)
	{
		return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
	}

	inline unsigned int ReadLE32(const unsigned char *p)
	{
		return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
	}

	//true if an image of this size, at this many bytes a pixel, can be held in a buffer whose size is kept in an int
	inline bool PixelBufferFits(long long width, long long height, long long bytesPerPixel)
	{
		if (width <= 0 || height <= 0 || bytesPerPixel <= 0) return false;
		if (width > 0x7FFFFFFF || height > 0x7FFFFFFF) return false;
		//rows are padded to a multiple of four bytes in places, so leave room for that
		const long long rowBytes = width * bytesPerPixel + 3;
		return rowBytes <= 0x7FFFFFFF / height;
	}

	//true if count bytes starting at offset are inside a buffer of size bytes
	inline bool RangeFits(long long offset, long long count, long long size)
	{
		return offset >= 0 && count >= 0 && offset <= size && count <= size - offset;
	}

	//Where things are in a BMP file, after checking that they are really there
	struct BMPLayout
	{
		int width;
		int height; //always positive, see bTopDown
		bool bTopDown;
		int bitCount;
		int srcBytesPerPixel; //bitCount / 8, so 0 for a 1 bit image
		unsigned int compression;
		unsigned int headerSize;
		int pixelOffset;
		int pixelBytesAvailable; //from pixelOffset to the end of the buffer
		int fileBytesNeeded; //pixelOffset plus every row.  More than the buffer holds if the file is cut short (0 for RLE)
		bool bPixelsCutShort; //rows are missing at the end of the file: the loaders read them as zeros
		int srcRowBytes; //one row in the file, padding included (not meaningful for RLE)
		int paletteOffset;
		int paletteColors; //how many palette entries may be read, 0 if the image has no palette
	};

	//Fills in layout and returns NULL, or returns why the file can't be loaded.  inputSize is the size of the buffer
	//(use NormalizeInputSize on a size that may be unknown).  Mirrors what SoftSurface's two BMP loaders read:
	//the 40 byte info header, channel masks behind it for BI_BITFIELDS, a palette for 1 and 8 bit images, and
	//height rows of pixels (or an RLE8 stream) at the pixel offset.
	inline const char * ReadBMPLayout(const unsigned char *pMem, int inputSize, BMPLayout &layout)
	{
		const unsigned int C_COMPRESSION_NONE = 0, C_COMPRESSION_RLE8 = 1, C_COMPRESSION_BITFIELDS = 3;

		if (inputSize < C_BMP_FILE_HEADER_SIZE + C_BMP_INFO_HEADER_SIZE) return "the file is shorter than a BMP header";

		const unsigned char *pInfo = pMem + C_BMP_FILE_HEADER_SIZE;

		layout.headerSize = ReadLE32(pInfo);
		const int width = (int)ReadLE32(pInfo + 4);
		const int fileHeight = (int)ReadLE32(pInfo + 8);
		layout.bitCount = (int)ReadLE16(pInfo + 14);
		layout.compression = ReadLE32(pInfo + 16);
		const unsigned int colorsUsed = ReadLE32(pInfo + 32);

		if (width <= 0) return "bad width";
		if (fileHeight == 0 || fileHeight == (int)0x80000000) return "bad height";

		layout.width = width;
		layout.bTopDown = fileHeight < 0;
		layout.height = layout.bTopDown ? -fileHeight : fileHeight;
		layout.srcBytesPerPixel = layout.bitCount / 8;

		if (layout.srcBytesPerPixel > 4) return "unhandled bit depth";

		if (layout.compression != C_COMPRESSION_NONE && layout.compression != C_COMPRESSION_RLE8
			&& layout.compression != C_COMPRESSION_BITFIELDS)
		{
			return "unhandled compression";
		}

		if (layout.compression == C_COMPRESSION_BITFIELDS)
		{
			if (layout.srcBytesPerPixel != 2 && layout.srcBytesPerPixel != 4) return "bitfields at an unhandled bit depth";

			//three channel masks follow the 40 bytes, and a fourth (alpha) if the header is big enough to hold it
			const int maskBytes = layout.headerSize >= 56 ? 16 : 12;
			if (!RangeFits(C_BMP_FILE_HEADER_SIZE + C_BMP_INFO_HEADER_SIZE, maskBytes, inputSize)) return "channel masks are cut short";
		}

		if (layout.bTopDown && layout.compression == C_COMPRESSION_RLE8) return "a compressed BMP can't be stored top-down";

		//the loaders keep four bytes a pixel, and ask for four times that
		if (!PixelBufferFits(layout.width, layout.height, 16)) return "the image is too big";

		layout.pixelOffset = (int)ReadLE16(pMem + 10); //the loaders have always read 16 bits of this field
		if (layout.pixelOffset >= inputSize) return "the pixel data is missing";
		layout.pixelBytesAvailable = inputSize - layout.pixelOffset;

		long long rowBytes;
		if (layout.srcBytesPerPixel == 0)
		{
			rowBytes = ((long long)layout.width + 7) / 8;
		}
		else
		{
			rowBytes = (long long)layout.width * layout.srcBytesPerPixel;
		}
		rowBytes = (rowBytes + 3) / 4 * 4;
		layout.srcRowBytes = (int)rowBytes; //fits: it's no more than what PixelBufferFits allowed

		//Files that stop before their last rows exist in the wild (a few old DMODs have them) and have always
		//loaded, so that isn't an error: the caller is told, and must not read the rows that aren't there.
		layout.fileBytesNeeded = 0;
		layout.bPixelsCutShort = false;

		const bool bRLE = layout.compression == C_COMPRESSION_RLE8 && layout.srcBytesPerPixel == 1;
		if (!bRLE)
		{
			layout.fileBytesNeeded = (int)(layout.pixelOffset + rowBytes * layout.height); //fits, see PixelBufferFits above
			layout.bPixelsCutShort = layout.fileBytesNeeded > inputSize;
		}

		layout.paletteOffset = 0;
		layout.paletteColors = 0;

		if (layout.srcBytesPerPixel <= 1)
		{
			unsigned int colors = layout.srcBytesPerPixel == 0 ? 2 : 256;
			if (colorsUsed != 0) colors = colorsUsed;
			if (colors > (unsigned int)C_BMP_MAX_PALETTE_COLORS) colors = C_BMP_MAX_PALETTE_COLORS;

			const long long paletteOffset = (long long)C_BMP_FILE_HEADER_SIZE + layout.headerSize;
			if (!RangeFits(paletteOffset, (long long)colors * 4, inputSize)) return "the palette is cut short";

			layout.paletteOffset = (int)paletteOffset;
			layout.paletteColors = (int)colors;
		}

		return NULL;
	}
}

#endif // ImageSafety_h__
