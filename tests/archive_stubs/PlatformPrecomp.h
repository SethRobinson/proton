//Stand-ins for the few engine pieces shared/util/archive/TarHandler.cpp uses, so
//tests/archive_safety.cpp can build it without the rest of Proton.  This folder
//goes on the include path INSTEAD of shared/, never together with it.
//
//The stand-ins also keep a record of every folder TarHandler asks for and every
//file it opens for writing, which is what the test checks.

#ifndef ArchiveTestPlatformPrecomp_h__
#define ArchiveTestPlatformPrecomp_h__

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cassert>
#include <string>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

using namespace std;

typedef unsigned char uint8;

#define rt_min(rangeMin,rangeMax)    (((rangeMin) < (rangeMax)) ? (rangeMin) : (rangeMax))
#define SAFE_DELETE_ARRAY(p) { if(p) { delete[] (p);   (p)=NULL; } }

struct ArchiveTestRecord
{
	vector<string> dirsMade; //full paths, forward slashes
	vector<string> filesOpenedForWrite;
	vector<string> log;
};

inline ArchiveTestRecord & GetArchiveTestRecord()
{
	static ArchiveTestRecord record;
	return record;
}

inline void ArchiveTestLog(const char *pFormat, va_list args)
{
	char buffer[2048];
	vsnprintf(buffer, sizeof(buffer), pFormat, args);
	GetArchiveTestRecord().log.push_back(buffer);
}

inline void LogMsg(const char *pFormat, ...)
{
	va_list args;
	va_start(args, pFormat);
	ArchiveTestLog(pFormat, args);
	va_end(args);
}

inline void LogError(const char *pFormat, ...)
{
	va_list args;
	va_start(args, pFormat);
	ArchiveTestLog(pFormat, args);
	va_end(args);
}

//same contract as the engine's: makes every folder of path, one after the other, below basePath
inline void CreateDirectoryRecursively(string basePath, string path)
{
	for (size_t i = 0; i < basePath.size(); i++) if (basePath[i] == '\\') basePath[i] = '/';
	for (size_t i = 0; i < path.size(); i++) if (path[i] == '\\') path[i] = '/';
	if (!basePath.empty() && basePath[basePath.size() - 1] != '/') basePath += "/";

	string soFar;
	size_t start = 0;
	while (start <= path.size())
	{
		size_t end = path.find('/', start);
		if (end == string::npos) end = path.size();

		if (end > start)
		{
			soFar += path.substr(start, end - start);
			GetArchiveTestRecord().dirsMade.push_back(basePath + soFar);
#ifdef _WIN32
			_mkdir((basePath + soFar).c_str());
#else
			mkdir((basePath + soFar).c_str(), 0755);
#endif
			soFar += "/";
		}
		start = end + 1;
	}
}

inline FILE * ArchiveTestFopen(const char *pFileName, const char *pMode)
{
	if (strchr(pMode, 'w') || strchr(pMode, 'a') || strchr(pMode, '+'))
	{
		GetArchiveTestRecord().filesOpenedForWrite.push_back(pFileName);
	}
	return fopen(pFileName, pMode);
}

#endif // ArchiveTestPlatformPrecomp_h__
