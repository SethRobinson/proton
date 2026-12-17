//Regression tests for shared/util/archive (TarHandler, TarSafety) and the bzip2
//reader below it: well formed archives of every flavor DMODs come in must unpack
//exactly, broken or hostile ones must be refused without anything being made
//outside the destination folder, and none of them may crash.
//
//Builds without the engine (tests/archive_stubs stands in for it).  From the
//repo root:
//
//  (Windows, VS dev prompt; one line, with BZ standing for shared/util/bzip2)
//  cl /nologo /EHsc /W3 /WX /I tests/archive_stubs tests/archive_safety.cpp BZ/blocksort.c BZ/bzlib.c
//     BZ/compress.c BZ/crctable.c BZ/decompress.c BZ/huffman.c BZ/randtable.c /Fe:tests/output/archive_safety.exe
//
//  (Linux, Mac)
//  g++ -std=c++11 -Wall -Wextra -Werror -I tests/archive_stubs -c tests/archive_safety.cpp -o as.o
//  gcc -c shared/util/bzip2/{blocksort,bzlib,compress,crctable,decompress,huffman,randtable}.c
//  g++ as.o blocksort.o bzlib.o compress.o crctable.o decompress.o huffman.o randtable.o -o archive_safety
//
//Run it with one argument: an existing folder to work in.  It makes a "run"
//folder in there (and fails if one is already present, so point it at a new
//folder each time), writes only below it, and deletes nothing.
//Exit code 0 = all passed.

#include "PlatformPrecomp.h"
#include "../shared/util/bzip2/bzlib.h"

#include <sys/stat.h>

//the test also drives the tar parser directly, a few bytes at a time
#define private public
#define fopen ArchiveTestFopen
#include "../shared/util/archive/TarHandler.cpp"
#undef fopen
#undef private

static int g_checks = 0;
static int g_failures = 0;
static string g_currentCase;

static void Check(bool bOK, const string &what)
{
	g_checks++;
	if (bOK) return;
	g_failures++;
	printf("FAIL [%s] %s\n", g_currentCase.c_str(), what.c_str());
}

//------------------------------------------------------------------ files

static bool FileExists(const string &path)
{
	FILE *fp = fopen(path.c_str(), "rb");
	if (!fp) return false;
	fclose(fp);
	return true;
}

static bool DirExists(const string &path)
{
#ifdef _WIN32
	struct _stat info;
	return _stat(path.c_str(), &info) == 0 && (info.st_mode & _S_IFDIR) != 0;
#else
	struct stat info;
	return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
#endif
}

static bool ReadWholeFile(const string &path, string *pOut)
{
	pOut->clear();
	FILE *fp = fopen(path.c_str(), "rb");
	if (!fp) return false;
	char buffer[65536];
	size_t got;
	while ((got = fread(buffer, 1, sizeof(buffer), fp)) > 0) pOut->append(buffer, got);
	fclose(fp);
	return true;
}

static bool WriteWholeFile(const string &path, const string &data)
{
	FILE *fp = fopen(path.c_str(), "wb");
	if (!fp) return false;
	const bool bOK = data.empty() || fwrite(data.data(), 1, data.size(), fp) == data.size();
	fclose(fp);
	return bOK;
}

static bool FileIs(const string &path, const string &expected)
{
	string got;
	return ReadWholeFile(path, &got) && got == expected;
}

//------------------------------------------------------------------ building archives

enum eTarFlavor
{
	FLAVOR_POSIX,     //"ustar\0" "00"
	FLAVOR_GNU,       //"ustar  \0"
	FLAVOR_OLD_DMOD,  //"ustar\0\0\0", what the old DMOD packers write
	FLAVOR_V7         //no magic at all
};

static string OctalField(unsigned long long value, int digits)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%0*llo", digits, value);
	return buffer;
}

struct TarBuilder
{
	string data;

	//rawSize is copied into the 12 byte size field as is (padded with nulls)
	void AddHeaderRaw(const string &name, char type, const string &rawSize, eTarFlavor flavor, const string &prefix = "", const string &linkName = "")
	{
		tar_header header;
		memset(&header, 0, sizeof(header));

		memcpy(header.name, name.data(), rt_min(name.size(), sizeof(header.name)));
		memcpy(header.mode, "0000644", 7);
		memcpy(header.uid, "0000000", 7);
		memcpy(header.gid, "0000000", 7);
		memcpy(header.size, rawSize.data(), rt_min(rawSize.size(), sizeof(header.size)));
		memcpy(header.mtime, "14000000000", 11);
		header.typeflag = type;
		memcpy(header.linkname, linkName.data(), rt_min(linkName.size(), sizeof(header.linkname)));

		switch (flavor)
		{
		case FLAVOR_POSIX: memcpy(header.magic, "ustar", 6); memcpy(header.version, "00", 2); break;
		case FLAVOR_GNU: memcpy(header.magic, "ustar ", 6); memcpy(header.version, " ", 2); break;
		case FLAVOR_OLD_DMOD: memcpy(header.magic, "ustar", 6); break;
		case FLAVOR_V7: break;
		}

		memcpy(header.prefix, prefix.data(), rt_min(prefix.size(), sizeof(header.prefix)));

		memset(header.chksum, ' ', sizeof(header.chksum));
		unsigned int sum = 0;
		for (size_t i = 0; i < sizeof(header); i++) sum += ((const unsigned char*)&header)[i];
		const string sumText = OctalField(sum, 6);
		memcpy(header.chksum, sumText.data(), 6);
		header.chksum[6] = 0;

		data.append((const char*)&header, sizeof(header));
	}

	void AddFile(const string &name, const string &content, eTarFlavor flavor, char type = '0', const string &prefix = "")
	{
		AddHeaderRaw(name, type, OctalField(content.size(), 11), flavor, prefix);
		data += content;
		if (content.size() % 512) data.append(512 - content.size() % 512, '\0');
	}

	void AddDir(const string &name, eTarFlavor flavor, char type = '5')
	{
		AddHeaderRaw(name, type, OctalField(0, 11), flavor);
	}

	void AddBlock(char fill)
	{
		data.append(512, fill);
	}

	void End()
	{
		data.append(1024, '\0');
	}
};

static string BZip(const string &data)
{
	unsigned int destLen = (unsigned int)(data.size() + data.size() / 50 + 1024);
	string out(destLen, '\0');
	const int result = BZ2_bzBuffToBuffCompress(&out[0], &destLen, (char*)data.data(), (unsigned int)data.size(), 9, 0, 0);
	if (result != BZ_OK)
	{
		printf("FAIL: could not compress a test archive (%d)\n", result);
		exit(1);
	}
	out.resize(destLen);
	return out;
}

//text that doesn't compress to nothing, the same on every run
static string TestContent(size_t size, unsigned int seed)
{
	string out;
	out.reserve(size);
	unsigned int state = seed * 2654435761u + 12345u;
	while (out.size() < size)
	{
		state = state * 1664525u + 1013904223u;
		out += char(' ' + ((state >> 16) % 90));
		if ((state >> 28) == 0) out += "\r\n";
	}
	out.resize(size);
	return out;
}

//------------------------------------------------------------------ running one

struct ExtractResult
{
	TarHandler::eState state;
	int error;
	string firstDir;
};

static string g_workDir; //the folder we were given, no slash at the end
static string g_runRoot; //ends in a slash

//each case gets <run>/<case>/, and unpacks into <run>/<case>/deep/er/out/ so names that climb a few
//levels still land below <run> if the checks in TarHandler ever stop working
static string CaseRoot() { return g_runRoot + g_currentCase + "/"; }
static string CaseDest() { return CaseRoot() + "deep/er/out/"; }

static void BeginCase(const string &name)
{
	g_currentCase = name;
	CreateDirectoryRecursively(g_workDir, "run/" + name + "/deep/er/out");
	GetArchiveTestRecord() = ArchiveTestRecord();
}

static bool IsBelow(const string &dest, string path)
{
	for (size_t i = 0; i < path.size(); i++) if (path[i] == '\\') path[i] = '/';
	if (path.compare(0, dest.size(), dest) != 0) return false;
	const string rest = "/" + path.substr(dest.size()) + "/";
	if (rest.find("/../") != string::npos) return false;
#ifdef _WIN32
	if (rest.find(':') != string::npos) return false;
#endif
	return true;
}

//everything TarHandler made, or tried to make, has to be below the destination
static void CheckStayedInside()
{
	const ArchiveTestRecord &record = GetArchiveTestRecord();
	const string dest = CaseDest();

	for (size_t i = 0; i < record.dirsMade.size(); i++)
	{
		Check(IsBelow(dest, record.dirsMade[i]), "made a folder outside the destination: " + record.dirsMade[i]);
	}
	for (size_t i = 0; i < record.filesOpenedForWrite.size(); i++)
	{
		Check(IsBelow(dest, record.filesOpenedForWrite[i]), "wrote a file outside the destination: " + record.filesOpenedForWrite[i]);
	}
}

static ExtractResult ExtractFile(const string &archiveFile, bool bLimitToSingleSubDir, TarHandler *pHandler = NULL)
{
	TarHandler localHandler;
	TarHandler &handler = pHandler ? *pHandler : localHandler;

	GetArchiveTestRecord() = ArchiveTestRecord();
	handler.SetLimitOutputToSingleSubDir(bLimitToSingleSubDir);

	int calls = 0;
	if (handler.OpenFile(archiveFile, CaseDest()))
	{
		//the way UnpackArchiveComponent drives it: one call a frame for as long as the state says to
		while (handler.GetState() == TarHandler::STATE_BZIPPING && calls < 100000)
		{
			handler.ProcessChunk();
			calls++;
		}
	}
	Check(calls < 100000, "never left STATE_BZIPPING");
	Check(handler.GetState() == TarHandler::STATE_DONE || handler.GetState() == TarHandler::STATE_ERROR, "ended in neither DONE nor ERROR");

	//calling again after the end has to be harmless
	for (int i = 0; i < 3; i++) Check(!handler.ProcessChunk(), "ProcessChunk returned true after the end");

	ExtractResult result;
	result.state = handler.GetState();
	result.error = handler.GetError();
	result.firstDir = handler.GetFirstDirCreated();

	CheckStayedInside();
	return result;
}

static ExtractResult ExtractTar(const string &tarData, bool bLimitToSingleSubDir)
{
	const string archiveFile = CaseRoot() + "test.dmod";
	Check(WriteWholeFile(archiveFile, BZip(tarData)), "could not write " + archiveFile);
	return ExtractFile(archiveFile, bLimitToSingleSubDir);
}

static void ExpectRefused(const string &caseName, const TarBuilder &tar, bool bLimitToSingleSubDir = true)
{
	BeginCase(caseName);
	const ExtractResult result = ExtractTar(tar.data, bLimitToSingleSubDir);
	Check(result.state == TarHandler::STATE_ERROR, "a bad archive was not refused");
}

//------------------------------------------------------------------ TarSafety

static void TestParseOctal()
{
	BeginCase("parse_octal");

	struct { const char *pField; size_t len; bool bOK; unsigned long long value; } cases[] =
	{
		{"00000001474\0", 12, true, 0x33c},
		{"00000000000\0", 12, true, 0},
		{"       1474 ", 12, true, 0x33c},
		{"1474\0\0\0\0\0\0\0\0", 12, true, 0x33c},
		{"\0\0\0\0\0\0\0\0\0\0\0\0", 12, true, 0},
		{"            ", 12, true, 0},
		{"777777777777", 12, true, 0xfffffffffULL},        //no terminator: stops at the end of the field
		{"-0000000001\0", 12, false, 0},
		{"+0000000001\0", 12, false, 0},
		{"00000000009\0", 12, false, 0},
		{"0000000abc\0\0", 12, false, 0},
		{"0x1f\0\0\0\0\0\0\0\0", 12, false, 0},
		{"\x80\0\0\0\0\0\0\0\0\0\x10\0", 12, false, 0},    //base-256
		{"\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", 12, false, 0},
		{"12 34\0\0\0\0\0\0\0", 12, false, 0},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		unsigned long long value = 12345;
		const bool bOK = TarSafety::ParseOctal(cases[i].pField, cases[i].len, &value);
		char label[64];
		snprintf(label, sizeof(label), "size field case %d", (int)i);
		Check(bOK == cases[i].bOK, string(label) + ": accepted/refused wrong");
		if (bOK && cases[i].bOK) Check(value == cases[i].value, string(label) + ": wrong value");
	}
}

static void TestMakeRelativePath()
{
	BeginCase("relative_path");

	struct { const char *pName; bool bOK; const char *pPath; } cases[] =
	{
		{"dmod/story/start.c", true, "dmod/story/start.c"},
		{"dmod\\story\\start.c", true, "dmod/story/start.c"},
		{"dmod/sound/\\", true, "dmod/sound"},
		{"dmod/", true, "dmod"},
		{"./dmod/./a.c", true, "dmod/a.c"},
		{"dmod//a.c", true, "dmod/a.c"},
		{"./", true, ""},
		{"dmod/...hidden", true, "dmod/...hidden"},
		{"dmod/a..b/c", true, "dmod/a..b/c"},
		{"dmod/.git/x", true, "dmod/.git/x"},
		{"dmod/caf\xe9.c", true, "dmod/caf\xe9.c"},
		{"", false, ""},
		{"/etc/passwd", false, ""},
		{"\\windows\\x", false, ""},
		{"..", false, ""},
		{"../x", false, ""},
		{"dmod/../x", false, ""},
		{"dmod/..", false, ""},
		{"dmod\\..\\..\\x", false, ""},
		{"dmod/..\\x", false, ""},
		{"dmod/.. /x", false, ""},
		{"dmod/. ./x", false, ""},
		{"dmod/.../x", false, ""},
		{"dmod/ /x", false, ""},
		{"dmod/a\nb", false, ""},
		{"dmod/a\x01", false, ""},
		{"dmod/a\x7f", false, ""},
#ifdef _WIN32
		{"c:/x", false, ""},
		{"c:x", false, ""},
		{"dmod/a.c:stream", false, ""},
		{"dmod/nul", false, ""},
		{"dmod/NUL.txt", false, ""},
		{"dmod/con /x", false, ""},
		{"dmod/com1.c", false, ""},
		{"dmod/LPT9", false, ""},
		{"dmod/aux/x.c", false, ""},
		{"dmod/console.c", true, "dmod/console.c"},
		{"dmod/com10.c", true, "dmod/com10.c"},
		{"dmod/null", true, "dmod/null"},
#endif
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		string path = "untouched";
		const bool bOK = TarSafety::MakeRelativePath(cases[i].pName, &path);
		Check(bOK == cases[i].bOK, string("name \"") + cases[i].pName + "\": accepted/refused wrong");
		if (bOK && cases[i].bOK) Check(path == cases[i].pPath, string("name \"") + cases[i].pName + "\": became \"" + path + "\"");
	}

	string path;
	Check(!TarSafety::MakeRelativePath(string("dmod/") + string(TarSafety::C_MAX_NAME_LENGTH, 'a'), &path), "an overlong name was accepted");
	Check(!TarSafety::MakeRelativePath(string("dmod/a\0b", 8), &path), "a name with a null inside was accepted");
}

//------------------------------------------------------------------ good archives

static void AddUsualEntries(TarBuilder &tar, eTarFlavor flavor, const string &a, const string &b, const string &c)
{
	tar.AddFile("MyDmod/DMOD.DIZ", a, flavor);
	tar.AddFile("MyDmod/Story/START.C", b, flavor);
	tar.AddFile("MyDmod/Story/empty.c", "", flavor);
	tar.AddFile("MyDmod/tiles/Ts01.bmp", c, flavor);
}

static void CheckUsualEntries(const string &a, const string &b, const string &c)
{
	const string dest = CaseDest();
	Check(FileIs(dest + "mydmod/dmod.diz", a), "dmod.diz is wrong or missing");
	Check(FileIs(dest + "mydmod/story/start.c", b), "start.c is wrong or missing");
	Check(FileIs(dest + "mydmod/story/empty.c", ""), "empty.c is wrong or missing");
	Check(FileIs(dest + "mydmod/tiles/ts01.bmp", c), "ts01.bmp is wrong or missing");
}

static void TestGoodArchives()
{
	const string a = TestContent(300, 1);
	const string b = TestContent(512 * 3, 2);        //an exact number of blocks
	const string c = TestContent(1300 * 1024 + 77, 3); //spans more than one decompression buffer

	const eTarFlavor flavors[] = {FLAVOR_POSIX, FLAVOR_GNU, FLAVOR_OLD_DMOD, FLAVOR_V7};
	const char *flavorNames[] = {"good_posix", "good_gnu", "good_old_dmod", "good_v7"};

	for (int i = 0; i < 4; i++)
	{
		BeginCase(flavorNames[i]);
		TarBuilder tar;
		if (flavors[i] != FLAVOR_OLD_DMOD) tar.AddDir("MyDmod/", flavors[i], flavors[i] == FLAVOR_V7 ? '\0' : '5');
		AddUsualEntries(tar, flavors[i], a, b, c);
		if (flavors[i] != FLAVOR_V7) tar.AddDir("MyDmod/Sound/\\", flavors[i]); //the old packers write folders like this
		tar.End();

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "a good archive failed");
		Check(result.firstDir == "mydmod", "first dir is \"" + result.firstDir + "\"");
		CheckUsualEntries(a, b, c);
		if (flavors[i] != FLAVOR_V7) Check(DirExists(CaseDest() + "mydmod/sound"), "the empty folder is missing");
	}

	//what the old DMOD packers really produce: no padding after the last file, no end blocks
	BeginCase("good_old_dmod_unpadded");
	{
		TarBuilder tar;
		AddUsualEntries(tar, FLAVOR_OLD_DMOD, a, b, c);
		tar.AddHeaderRaw("MyDmod/last.c", '\0', OctalField(a.size(), 11), FLAVOR_OLD_DMOD);
		tar.data += a;

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "an unpadded archive failed");
		CheckUsualEntries(a, b, c);
		Check(FileIs(CaseDest() + "mydmod/last.c", a), "the unpadded last file is wrong or missing");
	}

	//junk where a header should be is stepped over in a ustar archive
	BeginCase("good_junk_blocks");
	{
		TarBuilder tar;
		tar.AddFile("MyDmod/DMOD.DIZ", a, FLAVOR_GNU);
		tar.AddBlock('\xff');
		tar.AddBlock('\0');
		tar.AddFile("MyDmod/Story/START.C", b, FLAVOR_GNU);
		tar.AddFile("MyDmod/Story/empty.c", "", FLAVOR_GNU);
		tar.AddBlock('\0');
		tar.AddFile("MyDmod/tiles/Ts01.bmp", c, FLAVOR_GNU);
		tar.AddBlock('\xff');
		tar.data.append(100, '\xff');

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "an archive with junk blocks failed");
		CheckUsualEntries(a, b, c);
	}

	//v7: a blank block right after an empty file is stepped over, any other blank block is the end
	BeginCase("good_v7_blank_after_empty");
	{
		TarBuilder tar;
		tar.AddFile("MyDmod/DMOD.DIZ", a, FLAVOR_V7);
		tar.AddFile("MyDmod/Story/empty.c", "", FLAVOR_V7);
		tar.AddBlock('\0');
		tar.AddFile("MyDmod/Story/START.C", b, FLAVOR_V7);
		tar.End();
		tar.AddFile("MyDmod/after_the_end.c", a, FLAVOR_V7);

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "a v7 archive failed");
		Check(FileIs(CaseDest() + "mydmod/story/start.c", b), "the file after the blank block is wrong or missing");
		Check(!FileExists(CaseDest() + "mydmod/after_the_end.c"), "read past the end of a v7 archive");
	}

	//a name that fills its field has no null; the mode field behind it must not leak into it
	for (int i = 0; i < 2; i++)
	{
		BeginCase(i ? "good_name100_v7" : "good_name100");
		const string longName = "MyDmod/" + string(100 - 7 - 2, 'n') + ".c";
		TarBuilder tar;
		tar.AddFile(longName, a, i ? FLAVOR_V7 : FLAVOR_GNU);
		tar.End();

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "failed on a 100 character name");
		Check(GetArchiveTestRecord().filesOpenedForWrite.size() == 1, "wrong number of files written");
		Check(FileIs(CaseDest() + "mydmod/" + string(100 - 7 - 2, 'n') + ".c", a), "the 100 character name came out wrong");
	}

	//POSIX prefix field
	BeginCase("good_prefix");
	{
		TarBuilder tar;
		tar.AddFile("Story/START.C", b, FLAVOR_POSIX, '0', "MyDmod/Deep");
		tar.AddFile("Story/OTHER.C", a, FLAVOR_GNU, '0', "ignored_in_gnu_archives"); //GNU keeps other things there
		tar.End();

		const ExtractResult result = ExtractTar(tar.data, false);
		Check(result.state == TarHandler::STATE_DONE, "failed on a prefixed name");
		Check(FileIs(CaseDest() + "mydmod/deep/story/start.c", b), "the prefixed file is wrong or missing");
		Check(FileIs(CaseDest() + "story/other.c", a), "the unprefixed file is wrong or missing");
	}

	//one handler, two archives in a row
	BeginCase("good_reuse");
	{
		TarBuilder first, second;
		first.AddFile("One/a.c", a, FLAVOR_GNU);
		first.End();
		second.AddFile("Two/b.c", b, FLAVOR_GNU);
		second.End();
		Check(WriteWholeFile(CaseRoot() + "one.dmod", BZip(first.data)), "could not write one.dmod");
		Check(WriteWholeFile(CaseRoot() + "two.dmod", BZip(second.data)), "could not write two.dmod");

		TarHandler handler;
		ExtractResult result = ExtractFile(CaseRoot() + "one.dmod", true, &handler);
		Check(result.state == TarHandler::STATE_DONE && result.firstDir == "one", "first archive failed");
		result = ExtractFile(CaseRoot() + "two.dmod", true, &handler);
		Check(result.state == TarHandler::STATE_DONE && result.firstDir == "two", "second archive failed");
		Check(FileIs(CaseDest() + "two/b.c", b), "second archive's file is wrong or missing");

		//stopping half way has to let go of the archive
		Check(handler.OpenFile(CaseRoot() + "one.dmod", CaseDest()), "could not reopen");
		handler.Kill();
		handler.Kill();
		Check(rename((CaseRoot() + "one.dmod").c_str(), (CaseRoot() + "one_renamed.dmod").c_str()) == 0, "the archive is still open after Kill");
	}
}

//the tar parser must come to the same result however the stream is cut up
static void TestChunking()
{
	const string a = TestContent(300, 4);
	const string b = TestContent(512 * 2, 5);
	const string c = TestContent(5000, 6);

	TarBuilder tar;
	tar.AddDir("MyDmod/", FLAVOR_GNU);
	AddUsualEntries(tar, FLAVOR_GNU, a, b, c);
	tar.AddBlock('\xff');
	tar.AddFile("MyDmod/link", "", FLAVOR_GNU, '2');
	tar.AddFile("MyDmod/PaxHeader/x", "20 path=whatever/x\n", FLAVOR_GNU, 'x');
	tar.AddFile("MyDmod/last.c", a, FLAVOR_GNU);
	tar.End();

	const int chunkSizes[] = {1, 7, 500, 511, 512, 513, 4096, (int)tar.data.size()};
	for (size_t i = 0; i < sizeof(chunkSizes) / sizeof(chunkSizes[0]); i++)
	{
		char name[64];
		snprintf(name, sizeof(name), "chunks_of_%d", chunkSizes[i]);
		BeginCase(name);

		TarHandler handler;
		handler.SetLimitOutputToSingleSubDir(true);
		handler.m_destPath = CaseDest();

		bool bOK = true;
		for (size_t pos = 0; pos < tar.data.size() && bOK; pos += chunkSizes[i])
		{
			const int amount = (int)rt_min(tar.data.size() - pos, (size_t)chunkSizes[i]);
			bOK = handler.WriteBZipStream((const uint8*)tar.data.data() + pos, amount);
		}
		handler.Kill();

		Check(bOK, "the parser gave up");
		CheckUsualEntries(a, b, c);
		Check(FileIs(CaseDest() + "mydmod/last.c", a), "the last file is wrong or missing");
		Check(!FileExists(CaseDest() + "mydmod/link") && !DirExists(CaseDest() + "mydmod/paxheader"), "made something for an entry that is no file");
		Check(GetArchiveTestRecord().filesOpenedForWrite.size() == 5, "wrong number of files written");
		CheckStayedInside();
	}
}

//------------------------------------------------------------------ bad archives

static void TestBadNames()
{
	const string content = "should never be written";

	struct { const char *pCase; const char *pName; char type; } cases[] =
	{
		{"name_dotdot_file", "../evil.txt", '0'},
		{"name_dotdot_deeper", "../../../evil.txt", '0'},
		{"name_dotdot_inside", "mydmod/../../../../evil.txt", '0'},
		{"name_dotdot_backslash", "mydmod\\..\\..\\..\\..\\evil.txt", '0'},
		{"name_dotdot_mixed", "mydmod/..\\../..\\../evil.txt", '0'},
		{"name_dotdot_dir", "../../../evildir/", '5'},
		{"name_dotdot_dir_inside", "mydmod/../../../../evildir/sub/", '5'},
		{"name_dotdot_only", "..", '5'},
		{"name_dotdot_v7_dir", "../../../evildir/", '\0'},
		{"name_dotdot_space", "mydmod/.. /.. /.. /.. /evil.txt", '0'},
		{"name_absolute", "/archive_safety_test_evil/evil.txt", '0'},
		{"name_absolute_backslash", "\\archive_safety_test_evil\\evil.txt", '0'},
		{"name_control_char", "mydmod/evil\n.txt", '0'},
#ifdef _WIN32
		{"name_drive", "c:/archive_safety_test_evil/evil.txt", '0'},
		{"name_drive_relative", "c:evil.txt", '0'},
		{"name_stream", "mydmod/dmod.diz:evil", '0'},
		{"name_device", "mydmod/nul", '0'},
		{"name_device_ext", "mydmod/Story/COM1.c", '0'},
#endif
	};

	const eTarFlavor flavors[] = {FLAVOR_GNU, FLAVOR_V7};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		for (int f = 0; f < 2; f++)
		{
			for (int bLimit = 0; bLimit < 2; bLimit++)
			{
				//the bad entry first, where nothing has been set up yet, and after a good one
				for (int bGoodFirst = 0; bGoodFirst < 2; bGoodFirst++)
				{
					TarBuilder tar;
					if (bGoodFirst) tar.AddFile("MyDmod/DMOD.DIZ", "fine", flavors[f]);
					tar.AddFile(cases[i].pName, cases[i].type == '5' ? "" : content, flavors[f], cases[i].type);
					tar.AddFile("MyDmod/after.c", "must not be reached", flavors[f]);
					tar.End();

					ExpectRefused(string(cases[i].pCase) + (f ? "_v7" : "_gnu") + (bLimit ? "_limit" : "") + (bGoodFirst ? "_second" : ""), tar, bLimit != 0);

					Check(GetArchiveTestRecord().dirsMade.size() == (bGoodFirst ? 1u : 0u), "folders were made for a refused entry");
					Check(GetArchiveTestRecord().filesOpenedForWrite.size() == (bGoodFirst ? 1u : 0u), "a refused entry was written");
					Check(!FileExists(CaseDest() + "mydmod/after.c"), "kept going after a refused entry");
					//where a name that climbs would end up if it were followed
					const string outside[] = {CaseRoot(), CaseRoot() + "deep/", CaseRoot() + "deep/er/"};
					for (size_t o = 0; o < sizeof(outside) / sizeof(outside[0]); o++)
					{
						Check(!FileExists(outside[o] + "evil.txt") && !DirExists(outside[o] + "evildir"), "something was made outside the destination, in " + outside[o]);
					}
				}
			}
		}
	}

	//a bad name in the prefix field
	{
		TarBuilder tar;
		tar.AddFile("evil.txt", content, FLAVOR_POSIX, '0', "mydmod/../../../..");
		tar.End();
		ExpectRefused("name_dotdot_prefix", tar);
		Check(GetArchiveTestRecord().dirsMade.empty() && GetArchiveTestRecord().filesOpenedForWrite.empty(), "a refused entry touched the disk");
	}
}

static void TestBadSizes()
{
	const char *sizes[] =
	{
		"-0000000001", "-1", "+0000000010", "99999999999", "0000000abc", "0x10",
		"\x80\0\0\0\0\0\0\0\0\0\x10\0", "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", "junk",
	};
	const size_t sizeLens[] = {11, 2, 11, 11, 10, 4, 12, 12, 4};

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
	{
		char name[64];
		snprintf(name, sizeof(name), "size_bad_%d", (int)i);

		TarBuilder tar;
		tar.AddFile("MyDmod/DMOD.DIZ", "fine", FLAVOR_GNU);
		tar.AddHeaderRaw("MyDmod/evil.c", '0', string(sizes[i], sizeLens[i]), FLAVOR_GNU);
		tar.data += TestContent(2048, 7);
		tar.End();
		ExpectRefused(name, tar);
		Check(!FileExists(CaseDest() + "mydmod/evil.c"), "a file with a bad size was made");
	}

	//a size far past the end of the archive: everything that is left goes into the file, and that's all
	BeginCase("size_huge");
	{
		const string rest = TestContent(3000, 8);
		TarBuilder tar;
		tar.AddHeaderRaw("MyDmod/big.c", '0', "777777777777", FLAVOR_GNU); //no terminator either
		tar.data += rest;

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "failed on an oversized entry");
		Check(FileIs(CaseDest() + "mydmod/big.c", rest), "an oversized entry got something other than the rest of the archive");
	}

	//a blank size field is an empty file
	BeginCase("size_blank");
	{
		TarBuilder tar;
		tar.AddHeaderRaw("MyDmod/blank.c", '0', "", FLAVOR_GNU);
		tar.AddFile("MyDmod/next.c", "next", FLAVOR_GNU);
		tar.End();

		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE, "failed on a blank size");
		Check(FileIs(CaseDest() + "mydmod/blank.c", "") && FileIs(CaseDest() + "mydmod/next.c", "next"), "files are wrong or missing");
	}
}

static void TestEntryTypes()
{
	//only folders and plain files get made; the data of anything else is stepped over
	BeginCase("types_skipped");
	{
		const string a = TestContent(700, 9);
		TarBuilder tar;
		tar.AddFile("MyDmod/DMOD.DIZ", a, FLAVOR_POSIX);
		tar.AddHeaderRaw("MyDmod/link", '2', OctalField(0, 11), FLAVOR_POSIX, "", "../../../../..");
		tar.AddFile("MyDmod/link/evil.txt", "through the link", FLAVOR_POSIX);
		tar.AddHeaderRaw("MyDmod/hard", '1', OctalField(0, 11), FLAVOR_POSIX, "", "MyDmod/DMOD.DIZ");
		tar.AddHeaderRaw("MyDmod/chardev", '3', OctalField(0, 11), FLAVOR_POSIX);
		tar.AddHeaderRaw("MyDmod/blockdev", '4', OctalField(0, 11), FLAVOR_POSIX);
		tar.AddHeaderRaw("MyDmod/fifo", '6', OctalField(0, 11), FLAVOR_POSIX);
		tar.AddFile("MyDmod/PaxHeaders.1/real.c", "30 path=../../../../evil.txt\n", FLAVOR_POSIX, 'x');
		tar.AddFile("MyDmod/real.c", a, FLAVOR_POSIX);
		tar.AddFile("/tmp/GlobalHead.1.1", "19 comment=hello\n", FLAVOR_POSIX, 'g'); //its name is never used, so it isn't checked
		tar.AddFile("MyDmod/sparse", TestContent(1024, 10), FLAVOR_GNU, 'S');
		tar.AddFile("MyDmod/vendor", TestContent(600, 11), FLAVOR_POSIX, 'Z');
		tar.AddFile("MyDmod/contig.c", a, FLAVOR_POSIX, '7');
		tar.AddFile("MyDmod/last.c", a, FLAVOR_POSIX);
		tar.End();

		const ExtractResult result = ExtractTar(tar.data, true);
		const string dest = CaseDest();
		Check(result.state == TarHandler::STATE_DONE, "failed on an archive with special entries");
		Check(FileIs(dest + "mydmod/real.c", a) && FileIs(dest + "mydmod/contig.c", a) && FileIs(dest + "mydmod/last.c", a), "lost its place after a special entry");
		Check(FileIs(dest + "mydmod/link/evil.txt", "through the link"), "the file below the link's name is wrong or missing");
		Check(!FileExists(g_runRoot + "evil.txt"), "a link or pax header was followed out of the destination");
		Check(!FileExists(dest + "mydmod/hard") && !FileExists(dest + "mydmod/chardev") && !FileExists(dest + "mydmod/blockdev")
			&& !FileExists(dest + "mydmod/fifo") && !FileExists(dest + "mydmod/sparse") && !FileExists(dest + "mydmod/vendor")
			&& !DirExists(dest + "mydmod/paxheaders.1"), "made something for an entry that is no file");
		Check(GetArchiveTestRecord().filesOpenedForWrite.size() == 5, "wrong number of files written");
	}

	{
		TarBuilder tar;
		tar.AddFile("MyDmod/DMOD.DIZ", "fine", FLAVOR_GNU);
		tar.AddFile("././@LongLink", string("MyDmod/") + string(150, 'l') + ".c", FLAVOR_GNU, 'L');
		tar.AddFile(string("MyDmod/") + string(93, 'l'), "long", FLAVOR_GNU);
		tar.End();
		ExpectRefused("types_gnu_long_name", tar);
		Check(GetArchiveTestRecord().filesOpenedForWrite.size() == 1, "wrote the cut off name of a long name entry");
	}
}

static void TestSubDirLimit()
{
	TarBuilder twoDirs;
	twoDirs.AddFile("MyDmod/DMOD.DIZ", "one", FLAVOR_GNU);
	twoDirs.AddFile("Other/DMOD.DIZ", "two", FLAVOR_GNU);
	twoDirs.End();

	ExpectRefused("limit_two_dirs", twoDirs);
	Check(!DirExists(CaseDest() + "other"), "a second subdir was made");

	BeginCase("nolimit_two_dirs");
	{
		const ExtractResult result = ExtractTar(twoDirs.data, false);
		Check(result.state == TarHandler::STATE_DONE && result.firstDir == "mydmod", "two subdirs failed without the limit");
		Check(FileIs(CaseDest() + "other/dmod.diz", "two"), "the second subdir's file is wrong or missing");
	}

	TarBuilder twoDirEntries;
	twoDirEntries.AddDir("MyDmod/", FLAVOR_GNU);
	twoDirEntries.AddDir("Other/", FLAVOR_GNU);
	twoDirEntries.End();
	ExpectRefused("limit_two_dir_entries", twoDirEntries);
	Check(!DirExists(CaseDest() + "other"), "a second subdir was made");

	TarBuilder baseFileFirst;
	baseFileFirst.AddFile("readme.txt", "in the base", FLAVOR_GNU);
	baseFileFirst.AddFile("MyDmod/DMOD.DIZ", "one", FLAVOR_GNU);
	baseFileFirst.End();
	ExpectRefused("limit_base_file_first", baseFileFirst);
	Check(!FileExists(CaseDest() + "readme.txt"), "a file was written to the base");

	TarBuilder baseFileLater;
	baseFileLater.AddFile("MyDmod/DMOD.DIZ", "one", FLAVOR_GNU);
	baseFileLater.AddFile("readme.txt", "in the base", FLAVOR_GNU);
	baseFileLater.End();
	ExpectRefused("limit_base_file_later", baseFileLater);
	Check(!FileExists(CaseDest() + "readme.txt"), "a file was written to the base");

	BeginCase("nolimit_base_file");
	{
		const ExtractResult result = ExtractTar(baseFileFirst.data, false);
		Check(result.state == TarHandler::STATE_DONE && result.firstDir == "mydmod", "a base file failed without the limit");
		Check(FileIs(CaseDest() + "readme.txt", "in the base"), "the base file is wrong or missing");
	}

	TarBuilder nothing;
	nothing.End();
	ExpectRefused("limit_empty_archive", nothing);

	BeginCase("limit_dot_slash");
	{
		TarBuilder tar;
		tar.AddDir("./", FLAVOR_GNU);
		tar.AddFile("./MyDmod/DMOD.DIZ", "one", FLAVOR_GNU);
		tar.End();
		const ExtractResult result = ExtractTar(tar.data, true);
		Check(result.state == TarHandler::STATE_DONE && result.firstDir == "mydmod", "a ./ archive failed");
		Check(FileIs(CaseDest() + "mydmod/dmod.diz", "one"), "the ./ archive's file is wrong or missing");
	}
}

//------------------------------------------------------------------ bzip2 level

static void ExpectFileRefused(const string &caseName, const string &fileData)
{
	BeginCase(caseName);
	const string archiveFile = CaseRoot() + "test.dmod";
	Check(WriteWholeFile(archiveFile, fileData), "could not write " + archiveFile);

	const ExtractResult result = ExtractFile(archiveFile, true);
	Check(result.state == TarHandler::STATE_ERROR, "a bad file was not refused");
	Check(result.error != BZ_OK, "no error code");
	Check(rename(archiveFile.c_str(), (CaseRoot() + "renamed.dmod").c_str()) == 0, "the bad file is still open");
}

struct BitReader
{
	const string &data;
	size_t pos;
	BitReader(const string &d) : data(d), pos(0) {}
	size_t Left() const { return data.size() * 8 - pos; }
	unsigned int Get(int count)
	{
		unsigned int value = 0;
		for (int i = 0; i < count; i++, pos++)
		{
			value = (value << 1) | (((unsigned char)data[pos / 8] >> (7 - pos % 8)) & 1u);
		}
		return value;
	}
};

struct BitWriter
{
	string data;
	size_t pos;
	BitWriter() : pos(0) {}
	void Put(unsigned int value, int count)
	{
		for (int i = count - 1; i >= 0; i--, pos++)
		{
			if (pos % 8 == 0) data += '\0';
			if ((value >> i) & 1u) data[pos / 8] = char((unsigned char)data[pos / 8] | (0x80u >> (pos % 8)));
		}
	}
};

//Rewrites the first block of a bzip2 stream so it declares selectorCount selectors (the format's
//field goes up to 32767, far more than a block can use).  The added ones are never used, so the
//stream still means the same thing.
static bool SetSelectorCount(const string &in, unsigned int selectorCount, string *pOut)
{
	BitReader reader(in);
	BitWriter writer;
	if (in.size() < 32) return false;

	writer.Put(reader.Get(32), 32); //BZh9
	const unsigned int magicHigh = reader.Get(24), magicLow = reader.Get(24);
	if (magicHigh != 0x314159 || magicLow != 0x265359) return false;
	writer.Put(magicHigh, 24);
	writer.Put(magicLow, 24);
	writer.Put(reader.Get(32), 32); //block crc
	writer.Put(reader.Get(1), 1);   //randomised
	writer.Put(reader.Get(24), 24); //origPtr

	const unsigned int used16 = reader.Get(16);
	writer.Put(used16, 16);
	for (int i = 0; i < 16; i++)
	{
		if (used16 & (0x8000u >> i)) writer.Put(reader.Get(16), 16);
	}

	writer.Put(reader.Get(3), 3); //nGroups

	const unsigned int oldCount = reader.Get(15);
	if (oldCount > selectorCount) return false;
	writer.Put(selectorCount, 15);

	for (unsigned int i = 0; i < oldCount; i++)
	{
		unsigned int bit;
		do
		{
			bit = reader.Get(1);
			writer.Put(bit, 1);
		} while (bit);
	}
	for (unsigned int i = oldCount; i < selectorCount; i++) writer.Put((i % 2) ? 2 : 0, (i % 2) ? 2 : 1); //"0" and "10" in turn

	while (reader.Left() >= 8) writer.Put(reader.Get(8), 8);
	if (reader.Left()) writer.Put(reader.Get((int)reader.Left()), (int)reader.Left());
	writer.Put(0, 8);

	*pOut = writer.data;
	return true;
}

static void TestBZip2Level()
{
	const string a = TestContent(4000, 12);
	TarBuilder tar;
	tar.AddFile("MyDmod/DMOD.DIZ", a, FLAVOR_GNU);
	tar.AddFile("MyDmod/Story/START.C", TestContent(9000, 13), FLAVOR_GNU);
	tar.End();
	const string good = BZip(tar.data);

	ExpectFileRefused("bz_not_bzip2", "<html><body>404, no such DMOD here</body></html>\n" + TestContent(5000, 14));
	ExpectFileRefused("bz_empty", "");
	ExpectFileRefused("bz_magic_only", "BZh9");
	ExpectFileRefused("bz_cut_short", good.substr(0, good.size() / 2));
	ExpectFileRefused("bz_cut_in_header", good.substr(0, 12));

	{
		string damaged = good;
		for (size_t i = damaged.size() / 2; i < damaged.size() / 2 + 8; i++) damaged[i] = char(damaged[i] ^ 0x5a);
		ExpectFileRefused("bz_damaged", damaged);
	}

	BeginCase("bz_missing_file");
	{
		TarHandler handler;
		Check(!handler.OpenFile(CaseRoot() + "there_is_no_such_file.dmod", CaseDest()), "opened a file that isn't there");
		Check(handler.GetState() == TarHandler::STATE_ERROR, "no error state for a missing file");
		Check(!handler.ProcessChunk(), "ProcessChunk returned true for a missing file");
	}

	//every selector count the format can express has to decode, to the same data
	const unsigned int selectorCounts[] = {18002, 18003, 20000, 32767};
	for (size_t i = 0; i < sizeof(selectorCounts) / sizeof(selectorCounts[0]); i++)
	{
		char name[64];
		snprintf(name, sizeof(name), "bz_selectors_%u", selectorCounts[i]);
		BeginCase(name);

		string padded;
		Check(SetSelectorCount(good, selectorCounts[i], &padded), "could not rewrite the stream");
		const string archiveFile = CaseRoot() + "test.dmod";
		Check(WriteWholeFile(archiveFile, padded), "could not write " + archiveFile);

		const ExtractResult result = ExtractFile(archiveFile, true);
		Check(result.state == TarHandler::STATE_DONE, "a stream with spare selectors failed");
		Check(FileIs(CaseDest() + "mydmod/dmod.diz", a), "a stream with spare selectors decoded wrong");
	}

	//more selectors declared than the stream goes on to list
	{
		string padded;
		SetSelectorCount(good, 32767, &padded);
		ExpectFileRefused("bz_selectors_cut_short", padded.substr(0, 200));
	}
}

//------------------------------------------------------------------ fuzz

//Scribbles over the headers of a small archive, mostly with the characters that matter in a name, and
//feeds the result in.  Whatever happens, nothing may be made outside the destination.
static void TestScribbledHeaders()
{
	BeginCase("scribble");

	//the same four entries with and without magic, headers at the offsets below
	TarBuilder bases[2];
	for (int i = 0; i < 2; i++)
	{
		const eTarFlavor flavor = i ? FLAVOR_V7 : FLAVOR_GNU;
		bases[i].AddDir("d/", flavor);
		bases[i].AddFile("d/a", "aaaa", flavor);
		bases[i].AddFile("d/b/c", TestContent(600, 15), flavor);
		bases[i].AddFile("d/e", "", flavor);
		bases[i].End();
	}

	const size_t headerOffsets[] = {0, 512, 1536, 3072};
	const char interesting[] = {'.', '.', '.', '/', '/', '\\', ':', ' ', '\0', 'a', '7', '5', '2', 'L', 'x', '-', '\x80'};

	unsigned int state = 20261217u;
	int refused = 0;

	for (int round = 0; round < 3000; round++)
	{
		string tarData = bases[(round / 2) % 2].data;
		const int changes = 1 + (round % 6);
		for (int i = 0; i < changes; i++)
		{
			state = state * 1664525u + 1013904223u;
			const size_t header = headerOffsets[(state >> 8) % 4];
			state = state * 1664525u + 1013904223u;
			//mostly the name (0-99), sometimes the size, type, magic or prefix
			size_t offset;
			switch ((state >> 12) % 8)
			{
			case 0: offset = 124 + (state >> 20) % 12; break;
			case 1: offset = 156; break;
			case 2: offset = 257 + (state >> 20) % 8; break;
			case 3: offset = 345 + (state >> 20) % 8; break;
			default: offset = (state >> 20) % 12; break;
			}
			state = state * 1664525u + 1013904223u;
			tarData[header + offset] = ((state >> 9) % 5 == 0) ? char(state >> 16) : interesting[(state >> 16) % sizeof(interesting)];
		}

		GetArchiveTestRecord() = ArchiveTestRecord();

		TarHandler handler;
		handler.SetLimitOutputToSingleSubDir((round % 2) == 0);
		handler.m_destPath = CaseDest();
		if (!handler.WriteBZipStream((const uint8*)tarData.data(), (int)tarData.size())) refused++;
		handler.Kill();

		CheckStayedInside();
		if (g_failures > 20) return;
	}

	Check(refused > 100, "the scribbled archives were hardly ever refused, is the test still doing anything?");
	Check(!DirExists(g_runRoot + "d") && !DirExists(CaseRoot() + "d") && !DirExists(CaseRoot() + "deep/d") && !DirExists(CaseRoot() + "deep/er/d"),
		"something was made outside the destination");
}

//------------------------------------------------------------------

int main(int argc, char **argv)
{
	if (argc != 2)
	{
		printf("Usage: archive_safety <an existing folder to work in>\n");
		return 2;
	}

	string workDir = argv[1];
	for (size_t i = 0; i < workDir.size(); i++) if (workDir[i] == '\\') workDir[i] = '/';
	while (!workDir.empty() && workDir[workDir.size() - 1] == '/') workDir.erase(workDir.size() - 1);

	if (workDir.empty() || !DirExists(workDir))
	{
		printf("FAIL: \"%s\" is not an existing folder\n", argv[1]);
		return 2;
	}

	g_workDir = workDir;
	g_runRoot = workDir + "/run/";
	if (DirExists(workDir + "/run"))
	{
		printf("FAIL: %s is already there from an earlier run, use a new folder\n", g_runRoot.c_str());
		return 2;
	}
	CreateDirectoryRecursively(g_workDir, "run");
	if (!DirExists(workDir + "/run"))
	{
		printf("FAIL: could not make %s\n", g_runRoot.c_str());
		return 2;
	}

	TestParseOctal();
	TestMakeRelativePath();
	TestGoodArchives();
	TestChunking();
	TestBadNames();
	TestBadSizes();
	TestEntryTypes();
	TestSubDirLimit();
	TestBZip2Level();
	TestScribbledHeaders();

	if (g_failures)
	{
		printf("archive_safety: FAIL (%d of %d checks)\n", g_failures, g_checks);
		return 1;
	}

	printf("archive_safety: PASS (%d checks)\n", g_checks);
	return 0;
}
