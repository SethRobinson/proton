//  ***************************************************************
//  TarHandler - Creation date: 01/01/2010
//  -------------------------------------------------------------
//  Robinson Technologies Copyright (C) 2010 - All Rights Reserved
//
//  ***************************************************************
//  Programmer(s):  Seth A. Robinson (seth@rtsoft.com)
//  ***************************************************************


//This can open a tar.bz2 file and extract all files in a single pass.  Doesn't support anything else!
//Works under windows and iphone
//Doesn't preserve filetimes

//Archives come from strangers (DMOD downloads), so nothing in one is trusted: every name is checked
//with TarSafety.h before a folder or file is made, and only folders and plain files are ever created.
//tests/archive_safety.cpp feeds it broken and hostile archives; run it after changing anything here.

#ifndef TarHandler_h__
#define TarHandler_h__

#include "BaseApp.h"
#include "../bzip2/bzlib.h"

#pragma pack(push, 1)
/* our version of the tar header structure */
struct tar_header
{
	char name[100];
	char mode[8];
	char uid[8];
	char gid[8];
	char size[12];
	char mtime[12];
	char chksum[8];
	char typeflag;
	char linkname[100];
	char magic[6];
	char version[2];
	char uname[32];
	char gname[32];
	char devmajor[8];
	char devminor[8];
	char prefix[155];
	char padding[12];
};

#pragma pack(pop)

#define C_BZIP_BUFFER_SIZE (1024*1024)

class TarHandler
{
public:
	TarHandler();
	virtual ~TarHandler();

	bool OpenFile(const string &fName, const string &destPath);
	void Kill();
	bool ProcessChunk(); //called until processing is complete.  returning false means it's done or there was an error.

	enum eState
	{
		STATE_NONE,
		STATE_BZIPPING,
		STATE_ERROR,
		STATE_DONE
	};

	eState GetState() {return m_state;}
	int GetError() {return m_error;} //valid if GetState() returns STATE_ERROR
	int GetTotalBytes() { return 0;} //uh, I guess we actually don't know
	int GetBytesWritten();
	string GetFirstDirCreated() {return m_firstDirCreated;}
	void SetLimitOutputToSingleSubDir(bool bLimitIt);

private:

	bool uncompressStream();
	void OnBZIPError(int error);
	void CloseStreams();
	bool WriteBZipStream(const uint8 *pData, int size);
	bool OnTarHeader();
	bool RejectArchive(const char *pReason);
	bool MakeEntryPath(const string &name, string *pPathOut);
	bool NoteTopLevelDir(const string &path, bool bIsDir);
	void OnEntryDataDone();

	FILE *m_fp;
	string m_destPath;
	bool m_bLimitOutputToSingleSubDir;

	BZFILE* m_bzf;
	int   m_bzerr, m_nread;
	uint8   * m_pBzipBuffer;
	eState m_state;
	int m_error; //valid if state is STATE_ERROR

	enum eTarState
	{
		TAR_STATE_FILLING_HEADER,
		TAR_STATE_WRITING_FILE, //also used to step over the data of entries we don't extract (m_fpOut is NULL then)
		TAR_STATE_READING_BLANK_PART,
		TAR_STATE_FINISHED
	};

	//for untarring
	tar_header m_tarHeader;
	int m_tarHeaderBytesRead;
	FILE *m_fpOut;
	eTarState m_tarState;
	unsigned long long m_tarFileOutBytesLeft;
	unsigned long long m_totalBytesWritten;
	int m_bytesNeededToReachBlock;
	bool m_bForceLowerCaseFileNames;
	string m_firstDirCreated; //Dink needs this info to figure out which DMOD dir to run fast
	bool m_bIsUSTARFormat; //we'll detect this
	bool m_bLastEntryWasEmpty;
};

#endif // TarHandler_h__
