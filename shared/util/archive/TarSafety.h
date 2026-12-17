//  ***************************************************************
//  TarSafety - Creation date: 12/17/2026
//  -------------------------------------------------------------
//  Robinson Technologies Copyright (C) 2026 - All Rights Reserved
//
//  ***************************************************************

//Checks TarHandler runs on everything it reads from an archive header before
//it touches the disk.  Header only and free of engine dependencies, so
//tests/archive_safety.cpp can build it on its own.

#ifndef TarSafety_h__
#define TarSafety_h__

#include <string>
#include <cstddef>

namespace TarSafety
{
	//longer than anything a tar header can hold (100 name + 155 prefix); also keeps odd input short
	const size_t C_MAX_NAME_LENGTH = 1024;

	//The text of a fixed-width header field, which only ends in a null when it is shorter than the field
	inline std::string FieldToString(const char *pField, size_t fieldLen)
	{
		size_t len = 0;
		while (len < fieldLen && pField[len] != 0) len++;
		return std::string(pField, len);
	}

	//A tar number: optional leading spaces, octal digits, then a space, a null or the end of the field.
	//A blank field reads as 0.  Anything else (a sign, letters, the base-256 form) is refused.
	//fieldLen is at most 12, so the value can't overflow.
	inline bool ParseOctal(const char *pField, size_t fieldLen, unsigned long long *pValueOut)
	{
		size_t i = 0;
		while (i < fieldLen && pField[i] == ' ') i++;

		unsigned long long value = 0;
		for (; i < fieldLen; i++)
		{
			const char c = pField[i];
			if (c < '0' || c > '7') break;
			value = (value << 3) | (unsigned long long)(c - '0');
		}

		for (; i < fieldLen; i++)
		{
			if (pField[i] != 0 && pField[i] != ' ') return false;
		}

		*pValueOut = value;
		return true;
	}

	inline bool IsSlash(char c)
	{
		return c == '/' || c == '\\';
	}

	inline bool EndsWithSlash(const std::string &name)
	{
		return !name.empty() && IsSlash(name[name.size() - 1]);
	}

#ifdef _WIN32
	//Names Windows hands to a device whatever folder they are in, with or without an extension
	inline bool IsWindowsDeviceName(const std::string &part)
	{
		std::string base = part.substr(0, part.find('.'));
		while (!base.empty() && base[base.size() - 1] == ' ') base.erase(base.size() - 1);
		for (size_t i = 0; i < base.size(); i++)
		{
			if (base[i] >= 'A' && base[i] <= 'Z') base[i] = char(base[i] - 'A' + 'a');
		}

		if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$") return true;
		if (base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) && base[3] >= '0' && base[3] <= '9') return true;
		return false;
	}
#endif

	//One name between slashes.  "." never gets here (MakeRelativePath drops it).
	inline bool IsSafePathPart(const std::string &part)
	{
		//"..", and the things Windows trims down to it or to nothing ("...", ".. ", " ")
		bool bOnlyDotsAndSpaces = true;
		for (size_t i = 0; i < part.size(); i++)
		{
			if (part[i] != '.' && part[i] != ' ')
			{
				bOnlyDotsAndSpaces = false;
				break;
			}
		}
		if (bOnlyDotsAndSpaces) return false;

#ifdef _WIN32
		if (part.find(':') != std::string::npos) return false; //a drive, or a stream of another file
		if (IsWindowsDeviceName(part)) return false;
#endif
		return true;
	}

	//Turns the name stored in an archive into a path that stays below whatever folder it gets joined to:
	//forward slashes only, no empty or "." parts, no trailing slash.  False means don't use the name at
	//all (absolute, climbs out with "..", control characters, too long).  *pPathOut can come back empty
	//("./"), meaning the folder itself.
	inline bool MakeRelativePath(const std::string &name, std::string *pPathOut)
	{
		pPathOut->clear();

		if (name.empty() || name.size() > C_MAX_NAME_LENGTH) return false;
		if (IsSlash(name[0])) return false;

		std::string part;
		for (size_t i = 0; i <= name.size(); i++)
		{
			const char c = (i < name.size()) ? name[i] : '/';

			if (!IsSlash(c))
			{
				if ((unsigned char)c < 0x20 || c == 0x7f) return false;
				part += c;
				continue;
			}

			if (part.empty() || part == ".")
			{
				part.clear();
				continue;
			}

			if (!IsSafePathPart(part)) return false;

			if (!pPathOut->empty()) *pPathOut += '/';
			*pPathOut += part;
			part.clear();
		}

		return true;
	}
}

#endif // TarSafety_h__
