#include "../../../ps2/veronica/prog/gdlib.h"
#include "../../../ps2/veronica/prog/ps2_sg_maloc.h"
#include "../../../ps2/veronica/prog/main.h"

extern void pcOsStartupLog(const char* message);

unsigned char* pDirWork;
unsigned char* pDirTbl;
GDFS_DIRREC GdDirRec;
unsigned int RequestReadFlag;
unsigned int RequestReadBufferFlag;
unsigned int RequestMultiReadFlag;
LFOPEN_INFO LfOpenInfo[14];
unsigned int StatusUpdateCounter;
unsigned int GdErrorFlag;
unsigned int DiscOpenTrayFlag;
unsigned int MaxDirectoryEntry = 512;
/* unused below */
/*unsigned int NewDiscCheckSw; 
GDFS CurrentGdFs; 
GDFS CurrentGdFsBuf; 
GDFS LfGdFs;*/ 

// 100% matching!
void LfInitLib() 
{
    unsigned int i;
    
    for (i = 0; i < 14; i++) 
    { 
        LfOpenInfo[i].Flag = 0; 
    } 
} 

// 100% matching! 
void CallbackGdErrorFunc(int param, int err) // first parameter is not present on the debugging symbols
{
    if ((err == -23) || (err == -33)) 
    { 
        GdErrorFlag = 1; 
    }
}

// 100% matching! 
unsigned int InitGdSystem() 
{ 
    unsigned int i;
    int GdErrorCode;

    pcOsStartupLog("InitGdSystem: before allocating pDirWork");
    pDirWork = syMalloc(5484);
    pcOsStartupLog((pDirWork != NULL) ? "InitGdSystem: pDirWork allocated" : "InitGdSystem: pDirWork allocation FAILED");

    pcOsStartupLog("InitGdSystem: before allocating pDirTbl");
    pDirTbl = syMalloc((MaxDirectoryEntry * 44) + 16);
    pcOsStartupLog((pDirTbl != NULL) ? "InitGdSystem: pDirTbl allocated" : "InitGdSystem: pDirTbl allocation FAILED");

    if ((pDirWork == NULL) || (pDirTbl == NULL))
    {
        pcOsStartupLog("InitGdSystem: directory allocation failed; aborting");
        return 1;
    }

    RequestReadFlag = 0; 
    RequestReadBufferFlag = 0; 
    RequestMultiReadFlag = 0; 

    LfInitLib();

    for (i = 0; i < 128; i++) 
    { 
        pcOsStartupLog("InitGdSystem: before gdFsInit");
        GdErrorCode = gdFsInit(14, (void*)pDirWork, MaxDirectoryEntry, pDirTbl);
        pcOsStartupLog("InitGdSystem: gdFsInit returned"); 

        if ((GdErrorCode == -23) || (GdErrorCode == -33)) 
        {
            break;
        }

        if (GdErrorCode == 0) 
        {
            pcOsStartupLog("InitGdSystem: before gdFsCreateDirhn");
            GdDirRec = gdFsCreateDirhn((void*)pDirTbl, MaxDirectoryEntry);
            pcOsStartupLog("InitGdSystem: after gdFsCreateDirhn");
            
            pcOsStartupLog("InitGdSystem: before gdFsLoadDir");
            gdFsLoadDir("\\", GdDirRec);
            pcOsStartupLog("InitGdSystem: after gdFsLoadDir"); 
            pcOsStartupLog("InitGdSystem: before gdFsSetDir");
            gdFsSetDir(GdDirRec);
            pcOsStartupLog("InitGdSystem: after gdFsSetDir");

            pcOsStartupLog("InitGdSystem: before gdFsEntryErrFuncAll");
            gdFsEntryErrFuncAll((GDFS_ERRFUNC)CallbackGdErrorFunc, NULL);
            pcOsStartupLog("InitGdSystem: after gdFsEntryErrFuncAll; returning success"); 

            return 0; 
        }
    } 

    return 1; 
} 

// 100% matching!
unsigned int InitGdSystemEx(unsigned int MaxDirNum)
{
    MaxDirectoryEntry = MaxDirNum; 
    
    return InitGdSystem(); 
}

// 100% matching! 
void ExitGdSystem() 
{ 
    syFree(pDirTbl); 
    syFree(pDirWork); 

    gdFsFinish(); 
} 

// 100% matching! 
int GetFileSize(char* FileName)
{ 
    GDFS_DIRINFO DirInfo;

    if (gdFsGetDirInfo(FileName, &DirInfo) == 0) 
    {
        return DirInfo.fsize;
    }
    else 
    {
        return 0;
    }
} 

// 100% matching! 
int ReadFileEx(char* FileName, void* ReadAddress)
{
    GDFS GdFs;
    int FileSize;

    if (DiscOpenTrayFlag == -1) 
    { 
        return 1; 
    }

    if ((GdFs = gdFsOpen(FileName, GdDirRec)) == NULL)
    {
        return 1; 
    }

    gdFsGetFileSize(GdFs, &FileSize);

    if (gdFsRead(GdFs, (FileSize + 2047) / 2048, ReadAddress) != 0)
    { 
        return 1; 
    }

    gdFsClose(GdFs);

    return 0; 
} 

// 100% matching! 
unsigned int CheckOpenTray()
{ 
    int Stat;

    Stat = gdFsGetDrvStat(); 

    if ((Stat == 6) || (Stat == 9))
    {
        DiscOpenTrayFlag = -1; 
        
        return -1; 
    }

    StatusUpdateCounter--; 
    
    if (!(StatusUpdateCounter & 0x1F)) 
    { 
        gdFsReqDrvStat(); 
    }

    DiscOpenTrayFlag = 0;
    
    return 0; 
} 
