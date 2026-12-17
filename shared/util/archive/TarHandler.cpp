#include "PlatformPrecomp.h"
#include "TarHandler.h"
#include "TarSafety.h"

#define C_TAR_BLOCK_SIZE 512

//a header is one block exactly, the parser counts on it
typedef char tar_header_must_be_one_block[(sizeof(tar_header) == C_TAR_BLOCK_SIZE) ? 1 : -1];

TarHandler::TarHandler()
{
	m_fp = NULL;
	m_fpOut = NULL;
	m_bzf = NULL;
	m_bzerr = BZ_OK;
	m_nread = 0;
	m_error = 0;
	m_pBzipBuffer = NULL;
	m_bLimitOutputToSingleSubDir = false;
	Kill();
}

TarHandler::~TarHandler()
{
	Kill();
	SAFE_DELETE_ARRAY(m_pBzipBuffer);
}

//Lets go of the bzip2 reader and both files.  Safe to call at any point, any number of times.
void TarHandler::CloseStreams()
{
	if (m_bzf)
	{
		int bzerrDummy;
		BZ2_bzReadClose(&bzerrDummy, m_bzf);
		m_bzf = NULL;
	}

	if (m_fp)
	{
		fclose(m_fp);
		m_fp = NULL;
	}

	if (m_fpOut)
	{
		fclose(m_fpOut);
		m_fpOut = NULL;
	}
}

void TarHandler::Kill()
{
	CloseStreams();

	m_state = STATE_NONE;
	memset(&m_tarHeader, 0, sizeof(tar_header));
	m_tarHeaderBytesRead = 0;
	m_tarState = TAR_STATE_FILLING_HEADER;
	m_tarFileOutBytesLeft = 0;
	m_totalBytesWritten = 0;
	m_bytesNeededToReachBlock = 0;
	m_bForceLowerCaseFileNames = true;
	m_bIsUSTARFormat = false; //we'll detect this
	m_bLastEntryWasEmpty = false;
}

void TarHandler::OnBZIPError(int error)
{
	CloseStreams();
	m_state = STATE_ERROR;
	m_error = error;
	LogError("TarHandler: Error %d", error);
}

int TarHandler::GetBytesWritten()
{
	if (m_totalBytesWritten > 0x7fffffffULL) return 0x7fffffff;
	return (int)m_totalBytesWritten;
}

//Stops the whole extraction.  Returns false so callers can "return RejectArchive(...)".
bool TarHandler::RejectArchive(const char *pReason)
{
	LogMsg("TarHandler: Refusing this archive: %s", pReason);
	OnBZIPError(BZ_DATA_ERROR);
	return false;
}

//The checked path of an entry, relative to m_destPath.  False (archive refused) if the name isn't one we'll use.
bool TarHandler::MakeEntryPath(const string &name, string *pPathOut)
{
	string fixedName = name;

	if (m_bForceLowerCaseFileNames)
	{
		for (size_t i = 0; i < fixedName.size(); i++)
		{
			if (fixedName[i] >= 'A' && fixedName[i] <= 'Z') fixedName[i] = char(fixedName[i] - 'A' + 'a');
		}
	}

	if (!TarSafety::MakeRelativePath(fixedName, pPathOut))
	{
		return RejectArchive("it has a file name that would write to a sketchy place, we don't trust it");
	}

	return true;
}

//Keeps track of the first folder the archive makes in the base, and applies SetLimitOutputToSingleSubDir
bool TarHandler::NoteTopLevelDir(const string &path, bool bIsDir)
{
	const size_t slashPos = path.find('/');

	if (slashPos == string::npos && !bIsDir)
	{
		//a file in the base itself
		if (m_bLimitOutputToSingleSubDir)
		{
			return RejectArchive("it writes a file outside of its subdir");
		}
		return true;
	}

	const string topDir = path.substr(0, slashPos);

	if (m_firstDirCreated.empty())
	{
		//this is some extra info Dink might want
		m_firstDirCreated = topDir;
	}
	else if (m_bLimitOutputToSingleSubDir && topDir != m_firstDirCreated)
	{
		return RejectArchive("it tries to write to more than one subdir.  Weird");
	}

	return true;
}

//Called when all the data of the current entry has gone by
void TarHandler::OnEntryDataDone()
{
	if (m_fpOut)
	{
		fclose(m_fpOut);
		m_fpOut = NULL;
	}

	m_tarState = (m_bytesNeededToReachBlock == 0) ? TAR_STATE_FILLING_HEADER : TAR_STATE_READING_BLANK_PART;
}

//m_tarHeader holds a complete 512 byte block that sits where a header should be.  Decides what it is and
//sets up the state for what follows.  Nothing here may touch the disk before the name has been checked.
bool TarHandler::OnTarHeader()
{
	const bool bLastEntryWasEmpty = m_bLastEntryWasEmpty;
	m_bLastEntryWasEmpty = false;

	if (memcmp(m_tarHeader.magic, "ustar", 5) == 0)
	{
		m_bIsUSTARFormat = true;
	}
	else
	{
		if (m_bIsUSTARFormat)
		{
			//Not a header.  Blank blocks, and the junk some DMOD packers leave after the last file, land here: step over it
			return true;
		}

		//Probably the older v7 format, which has no magic to check  ( https://github.com/SethRobinson/RTDink/issues/6 )

		if (bLastEntryWasEmpty && m_tarHeader.name[1] == 0)
		{
			//Next is a null, so that can't be a filename.  Some v7 packers put a blank block after an empty file
			return true;
		}
	}

	//note:  files can be 0 size, so we can't check by that..
	if (m_tarHeader.name[0] == 0)
	{
		m_tarState = TAR_STATE_FINISHED;
		return true;
	}

	unsigned long long entrySize = 0;
	if (!TarSafety::ParseOctal(m_tarHeader.size, sizeof(m_tarHeader.size), &entrySize))
	{
		return RejectArchive("it has a damaged file size");
	}

	string name = TarSafety::FieldToString(m_tarHeader.name, sizeof(m_tarHeader.name));

	if (memcmp(m_tarHeader.magic, "ustar\0", 6) == 0 && m_tarHeader.prefix[0] != 0)
	{
		//the POSIX way of storing a path too long for the name field
		name = TarSafety::FieldToString(m_tarHeader.prefix, sizeof(m_tarHeader.prefix)) + "/" + name;
	}

	const char type = m_tarHeader.typeflag;
	const bool bIsPlainFileType = (type == 0 || type == '0' || type == '7');

	if (type == '5' || (bIsPlainFileType && TarSafety::EndsWithSlash(name)))
	{
		//a directory.  It has no data, the next block is another header
		string path;
		if (!MakeEntryPath(name, &path)) return false;

		if (!path.empty())
		{
			if (!NoteTopLevelDir(path, true)) return false;
			CreateDirectoryRecursively(m_destPath, path);
		}
		return true;
	}

	if (bIsPlainFileType)
	{
		string path;
		if (!MakeEntryPath(name, &path)) return false;

		if (!path.empty())
		{
			if (!NoteTopLevelDir(path, false)) return false;

			const size_t lastSlashPos = path.rfind('/');
			if (lastSlashPos != string::npos)
			{
				CreateDirectoryRecursively(m_destPath, path.substr(0, lastSlashPos));
			}

			//open the file for writing
			m_fpOut = fopen((m_destPath + path).c_str(), "wb");
			if (!m_fpOut)
			{
				OnBZIPError(BZ_IO_ERROR);
				return false;
			}
		}
	}
	else if (type == 'L' || type == 'K')
	{
		//the real name of the next entry is in this one's data.  Carrying on would write that entry under a cut off name
		return RejectArchive("it uses GNU long file names, which aren't supported");
	}
	else
	{
		//Links, devices, pax headers and whatever else: we only ever make folders and plain files, so
		//nothing is created for these.  Its data (if any) is stepped over, m_fpOut stays NULL.
	}

	m_tarFileOutBytesLeft = entrySize;
	m_bytesNeededToReachBlock = (C_TAR_BLOCK_SIZE - (int)(entrySize % C_TAR_BLOCK_SIZE)) % C_TAR_BLOCK_SIZE;

	if (entrySize == 0)
	{
		//well, 0 byte files are legal
		m_bLastEntryWasEmpty = true;
		OnEntryDataDone();
	}
	else
	{
		m_tarState = TAR_STATE_WRITING_FILE;
	}

	return true;
}

//Feeds a piece of the tar stream through.  False means the extraction is over: OnBZIPError was called.
bool TarHandler::WriteBZipStream(const uint8 *pData, int size)
{
	while (size > 0)
	{
		switch (m_tarState)
		{
		case TAR_STATE_FILLING_HEADER:
		{
			const int amountToRead = rt_min(size, C_TAR_BLOCK_SIZE - m_tarHeaderBytesRead);
			memcpy(((char*)&m_tarHeader) + m_tarHeaderBytesRead, pData, amountToRead);

			m_tarHeaderBytesRead += amountToRead;
			m_totalBytesWritten += amountToRead;
			pData += amountToRead;
			size -= amountToRead;

			if (m_tarHeaderBytesRead == C_TAR_BLOCK_SIZE)
			{
				//got a whole block, never look at one before that
				m_tarHeaderBytesRead = 0;
				if (!OnTarHeader()) return false;
			}
		}
		break;

		case TAR_STATE_WRITING_FILE:
		{
			int amountToRead = size;
			if ((unsigned long long)amountToRead > m_tarFileOutBytesLeft) amountToRead = (int)m_tarFileOutBytesLeft;

			if (m_fpOut && amountToRead > 0)
			{
				if (fwrite(pData, 1, amountToRead, m_fpOut) != (size_t)amountToRead)
				{
					OnBZIPError(BZ_IO_ERROR);
					return false;
				}
			}

			m_totalBytesWritten += amountToRead;
			m_tarFileOutBytesLeft -= amountToRead;
			pData += amountToRead;
			size -= amountToRead;

			if (m_tarFileOutBytesLeft == 0)
			{
				//DONE WITH THIS FILE
				OnEntryDataDone();
			}
		}
		break;

		case TAR_STATE_READING_BLANK_PART:
		{
			const int amountToRead = rt_min(size, m_bytesNeededToReachBlock);
			m_totalBytesWritten += amountToRead;

			m_bytesNeededToReachBlock -= amountToRead;
			if (m_bytesNeededToReachBlock == 0) m_tarState = TAR_STATE_FILLING_HEADER;
			pData += amountToRead;
			size -= amountToRead;
		}
		break;

		case TAR_STATE_FINISHED:
		default:
			//whatever comes after the end of the archive is ignored
			m_totalBytesWritten += size;
			return true;
		}
	}

	return true; //success
}

//Decompresses the next piece and untars it.  True means call again; false means it finished or failed, GetState() says which.
bool TarHandler::uncompressStream()
{
	if (!m_fp)
	{
		OnBZIPError(BZ_IO_ERROR);
		return false;
	}

	if (!m_bzf)
	{
		if (!m_pBzipBuffer)
		{
			m_pBzipBuffer = new uint8[C_BZIP_BUFFER_SIZE];
		}

		if (ferror(m_fp))
		{
			OnBZIPError(BZ_IO_ERROR);
			return false;
		}

		m_bzf = BZ2_bzReadOpen(&m_bzerr, m_fp, 0, (int)true, NULL, 0);
		if (m_bzf == NULL || m_bzerr != BZ_OK)
		{
			LogMsg("Got an error %d", m_bzerr);
			OnBZIPError((m_bzerr != BZ_OK) ? m_bzerr : BZ_IO_ERROR);
			return false;
		}
	}

	m_nread = BZ2_bzRead(&m_bzerr, m_bzf, m_pBzipBuffer, C_BZIP_BUFFER_SIZE);

	if (m_bzerr != BZ_OK && m_bzerr != BZ_STREAM_END)
	{
		//not a bzip2 file, damaged, cut short...
		OnBZIPError(m_bzerr);
		return false;
	}

	if (m_nread > 0)
	{
		if (!WriteBZipStream(m_pBzipBuffer, m_nread)) return false;
	}

	if (m_bzerr == BZ_OK) return true; //no error yet, completed this cycle

	//BZ_STREAM_END, that was all of it

	if (m_bLimitOutputToSingleSubDir && m_firstDirCreated.empty())
	{
		return RejectArchive("there is no subdir in it");
	}

	const bool bReadError = ferror(m_fp) != 0;
	CloseStreams();

	if (bReadError)
	{
		OnBZIPError(BZ_IO_ERROR);
		return false;
	}

	m_state = STATE_DONE;
	return false;
}


bool TarHandler::OpenFile( const string &fName, const string &destPath )
{
	Kill();
	m_firstDirCreated.clear();

	if (destPath.length() > 0 && destPath[destPath.length() - 1] != '/' && destPath[destPath.length() - 1] != '\\')
	{
#ifdef _DEBUG
		LogMsg("TarHandler::OpenFile: destPath must end in a slash or backslash, adding one for you");
#endif
		m_destPath = destPath + "/";
	}
	else
	{
		m_destPath = destPath;
	}

	m_fp = fopen(fName.c_str(), "rb");

	if (!m_fp)
	{
		LogMsg("TarHandler::OpenFile: Couldn't find file %s", fName.c_str());
		OnBZIPError(BZ_IO_ERROR);
		return false;
	}

	m_state = STATE_BZIPPING;
	return true;
}

bool TarHandler::ProcessChunk()
{
	switch (m_state)
	{
	case STATE_BZIPPING:
		return uncompressStream();

	default:
		return false; //done I guess
	}
}

void TarHandler::SetLimitOutputToSingleSubDir(bool bLimitIt)
{
	m_bLimitOutputToSingleSubDir = bLimitIt;
}
