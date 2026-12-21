#include <ultra64.h>
#include "macro.h"
#include "ob.h"
#include <deb.h>
#include <memp.h>
#include <assets/obseg/obseg.h>
#include "decompress.h"
#include "indy_comms.h"
#include "assets/obseg/file_resource_id_enums.h"
#ifdef _WIN64
extern void sl_fatalf(const char *fmt, unsigned value);
#endif
#ifndef __sgi
/* DIAGNOSTIC ONLY. Records which of four paths sized the window each load was
 * given, so the crash report and the bug mark can attribute an undersized
 * decompression destination instead of guessing. Plain stores; no allocator or
 * decompressor behaviour changes, and the matching build sees none of it. */
#include "../native/sl_load_window.h"
#endif

//bss
//800888b0

 resource_lookup_data_entry resource_lookup_data_array[OBJ_INDEX_MAX];


// data
//D:80046050
s32 ob_c_debug_notice_list_entry = 0;


#include <assets/obseg/file_resource_table.inc.c>
/* struct fileentry file_resource_table[] =
   {
       blah;
    };
 */


//D:800482D4
s32 file_entry_max = OBJ_INDEX_END;




void load_resource(u8 *ptrdata, s32 bytes,  fileentry *srcfile,  resource_lookup_data_entry *lookupdata)
{
    u8 *source;
#ifdef __sgi
    u8 buffer[0x2100];
#else
    struct huft buffer[SL_RZIP_HUFT_ENTRIES];
#endif
    s32 unused;


    if (bytes == 0)
    {
        romCopy(ptrdata, srcfile->hw_address, lookupdata->rom_size);
        return;
    }
    source = (ptrdata + bytes) - ((lookupdata->rom_size + 7) & -8);
    if ((u32) (source - ptrdata) < 8U)
    {
        lookupdata->poolRemaining = 0;
    }
    else
    {
#if DEBUG
        char sp54[128];
        u32  stack[2];
#endif

        romCopy(source, srcfile->hw_address, lookupdata->rom_size);
#ifndef __sgi
        /* The compressed input sits INSIDE the destination window, at its end.
         * That placement is what the zlib guard measures, so record it with the
         * window before the inflate that may never return. */
        sl_load_window_stream((unsigned) lookupdata->rom_size, source);
#endif
        lookupdata->poolRemaining = decompressdata(source, ptrdata, buffer);;
#if DEBUG
        if (result == 0)
        {
            sprintf(sp54, "DMA-Crash %s %d Ram: %02x%02x%02x%02x%02x%02x%02x%02x", "ob.c", 204, scratch[0], scratch[1], scratch[2], scratch[3], scratch[4], scratch[5], scratch[6], scratch[7]);
            crashSetMessage(sp54);
            CRASH();
        }
#endif

    }
}

void resource_load_from_indy(u8 *ptrdata, s32 bytes,  fileentry *srcfile,  resource_lookup_data_entry *lookupdata)
{
    u8 *pPayload;
#ifdef __sgi
    u8 buffer[8448];
#else
    struct huft buffer[SL_RZIP_HUFT_ENTRIES];
#endif
    s32 size;
    static const u8 rz_header_1[] = {0x11, 0x72, 0x00, 0x00};
    static const u8 rz_header_2[] = {0x11, 0x72, 0x00, 0x00};

    if (!bytes)
    {
        indycommHostLoadFile(srcfile->filename, ptrdata);
        return;
    }
    indycommHostCheckFileExists(srcfile->filename, &lookupdata->pc_size);
    pPayload = (ptrdata + bytes) - ((lookupdata->pc_size + 7) & -8);
    if ((pPayload - ptrdata) < 8U)
    {
        lookupdata->poolRemaining = 0;
    }
    else
    {
        indycommHostLoadFile(srcfile->filename, pPayload);
        if ((pPayload[0] == rz_header_1[0]) && (pPayload[1] == rz_header_2[1]))
        {
#ifndef __sgi
            sl_load_window_stream((unsigned) lookupdata->pc_size, pPayload);
#endif
            size = decompressdata(pPayload, ptrdata, (struct huft *) buffer);
        }
        else
        {
            bcopy(pPayload, ptrdata, lookupdata->pc_size);
            size = lookupdata->pc_size;
        }
        lookupdata->poolRemaining = size;
    }
}





void obInit(void)
{
    s32 size;
    s32 i;

    debTryAdd(&ob_c_debug_notice_list_entry, "ob_c_debug");
    
    for (i = 1; i < file_entry_max - 1; i++)
    {
        size = (file_resource_table[i + 1].hw_address - file_resource_table[i].hw_address);

        resource_lookup_data_array[i].rom_size = size;
        resource_lookup_data_array[i].poolRemaining = 0;
        resource_lookup_data_array[i].pc_size = 0;
        resource_lookup_data_array[i].rom_remaining = 0;

        if (size);
    }
}


#if !defined(LEFTOVERDEBUG)
/* VERSION_EU */
/* same as below version, shuffled in EU */
void obLoadBGFileBytesAtOffset(u8 *bgname, u8 *target, s32 offset, s32 len)
{
  s32 index;
   fileentry *fileentry;

  index = fileGetIndex(bgname);
  fileentry = &file_resource_table[index];

  if (resource_lookup_data_array[index].rom_size != 0)
  {
    //if the size of offset data would exceed file size, loop forever
    if ((resource_lookup_data_array[index].rom_size + 0xF) < (offset + len))
    {
      while (1){};
    }
    romCopy(target, &fileentry->hw_address[offset], len, fileentry);
  }

}
#endif

#if defined(LEFTOVERDEBUG)
/* no VERSION_EU */
void *_fileIndexLoadToBank(s32 index, FILELOADMETHOD param_2, s32 size, u8 bank)
{
    return fileIndexLoadToBank(index, param_2, size, bank);
}
#endif

#if defined(LEFTOVERDEBUG)
/* no VERSION_EU */
void *_fileIndexLoadToAddr(int index, FILELOADMETHOD param_2, u8 *ptrdata, int size)
{
    return fileIndexLoadToAddr(index, param_2, ptrdata, size);
}
#endif

void *_fileNameLoadToBank(char *filename, FILELOADMETHOD loadMethod, s32 size, u8 bank)
{
    return fileIndexLoadToBank(fileGetIndex(filename), loadMethod, size, bank);
}

void * _fileNameLoadToAddr(char *filename, FILELOADMETHOD loadMethod, u8 *ptrdata, s32 size)
{
    return fileIndexLoadToAddr(fileGetIndex(filename), loadMethod, ptrdata, size);
}

#if defined(LEFTOVERDEBUG)
/* no VERSION_EU */
/**
 * 0F18AC 7F0BCD7C
 * loads data stored at an offset of a bg file
 */
void obLoadBGFileBytesAtOffset(u8 *bgname, u8 *target, s32 offset, s32 len)
{
  s32 index;
   fileentry *fileentry;

  index = fileGetIndex(bgname);
  fileentry = &file_resource_table[index];

  if (resource_lookup_data_array[index].rom_size != 0)
  {
    //if the size of offset data would exceed file size, loop forever
    if ((resource_lookup_data_array[index].rom_size + 0xF) < (offset + len))
    {
      while (1){};
    }
    romCopy(target, &fileentry->hw_address[offset], len, fileentry);
  }

}
#endif





void *fileIndexLoadToBank(s32 index, FILELOADMETHOD loadMethod, s32 size, u8 bank) //#MATCH https://decomp.me/scratch/uqiBe
{
    resource_lookup_data_entry *info = &resource_lookup_data_array[index];
    s32                         bytes;
    void                       *ptrdata = NULL;
#ifndef __sgi
    /* The latch as it stood BEFORE any sizing decision in this call. The
     * allocation below can set it itself, and a load whose own size was taken
     * before that change is not mis-sized by it. */
    s32      sl_lw_latch = sl_load_window_latch();
    s32      sl_lw_prior = 0;
    unsigned sl_lw       = 0;
#endif

    if (loadMethod == FILELOADMETHOD_EXTRAMEM || loadMethod == FILELOADMETHOD_DEFAULT || loadMethod == 2)
    {
        // bytes = info->poolRemaining;
#ifndef __sgi
        sl_lw_prior = info->poolRemaining;  /* nonzero => the size is reused */
#endif
        if (info->poolRemaining == 0)
        { // verify pool remaining is 0
            info->poolRemaining = mempGetBankSizeLeft(bank);
            // info->poolRemaining = bytes;
        }
        bytes = info->poolRemaining;
#ifdef _WIN64
        if (sl_lw_prior != 0)
        {
            /* A cached size is the inflated size alone. The compressed file
             * is copied into the end of this window before inflation, so it
             * needs its own space even when the output size is known. */
            u32 sourcebytes = file_resource_table[index].hw_address != NULL
                ? info->rom_size : info->pc_size;
            u64 windowbytes = (u64)bytes + (((u64)sourcebytes + 7U) & ~(u64)7U);
            if (windowbytes > 0x7fffffffU)
            {
                sl_fatalf("sightline native: resource window too large (%u)\n",
                          (unsigned)index);
                return NULL;
            }
            bytes = (s32)windowbytes;
        }
#endif
        ptrdata             = mempAllocBytesInBank(bytes, bank); // get pointer to allocated space in bank
        info->rom_remaining = bytes;
#ifndef __sgi
        sl_lw = sl_load_window_open((int) bank, SL_LW_FROM_BANK,
                                    (int) sl_lw_prior, (int) sl_lw_latch,
                                    (unsigned) bytes, ptrdata);
#endif

        if (file_resource_table[index].hw_address == 0) //IF NULL, check indy
        {
            resource_load_from_indy(ptrdata, bytes, &file_resource_table[index], info);
        }
        else
        {
            load_resource(ptrdata, bytes, &file_resource_table[index], info);
        }
#ifndef __sgi
        /* poolRemaining now holds what the load produced: the inflated byte
         * count, or 0 both for an inflate failure and for the window that was
         * too small to hold the compressed input at all (the branch above). */
        sl_load_window_close(sl_lw, (int) info->poolRemaining);
#endif
        if (loadMethod != FILELOADMETHOD_EXTRAMEM)
        {
            // mempRealloc
            mempAddEntryOfSizeToBank(ptrdata, info->poolRemaining, bank);
        }
    }
    else // skipped in PD
    {
#ifndef __sgi
        sl_lw_prior = info->poolRemaining;
#endif
        if (info->poolRemaining == 0)
        {
            if (info->rom_size != 0)
            {
                info->poolRemaining = info->rom_size;
            }
            else
            {
                info->poolRemaining = info->pc_size;
            }
        }
        ptrdata             = mempAllocBytesInBank(info->poolRemaining, bank);
        info->rom_remaining = info->poolRemaining;
#ifndef __sgi
        sl_lw = sl_load_window_open((int) bank, SL_LW_FROM_FILESIZE,
                                    (int) sl_lw_prior, (int) sl_lw_latch,
                                    (unsigned) info->poolRemaining, ptrdata);
#endif

        if (file_resource_table[index].hw_address == 0)
        {
            resource_load_from_indy(ptrdata, 0, &file_resource_table[index], info);
        }
        else
        {
            load_resource(ptrdata, 0, &file_resource_table[index], info);
        }
#ifndef __sgi
        /* This branch hands the loaders a window of 0, which is a raw romCopy
         * and never an inflate, so the record closes with no stream recorded. */
        sl_load_window_close(sl_lw, (int) info->poolRemaining);
#endif
        if (size == 0)
        {
            info->loaded_bank = bank;
        }
    }
    return ptrdata;
}





void *fileIndexLoadToAddr(s32 index, FILELOADMETHOD loadMethod, void *ptrdata, s32 bytes) //#match https://decomp.me/scratch/YExRh
{
    resource_lookup_data_entry *info = &resource_lookup_data_array[index];
#ifndef __sgi
    s32      sl_lw_latch = sl_load_window_latch();
    unsigned sl_lw       = 0;
#endif

    if (!info->poolRemaining)
    {
        if (info->rom_size)
        {
            info->poolRemaining = info->rom_size;
        }
        else
        {
            info->poolRemaining = info->pc_size;
        }
    }
    if (loadMethod == FILELOADMETHOD_EXTRAMEM || loadMethod == FILELOADMETHOD_DEFAULT || loadMethod == 2)
    {
#ifndef __sgi
        /* Both the destination and the byte count come from the caller, and no
         * bank was asked about, so nothing memp decided sized this window. The
         * other branch below is given a window of 0, which is a raw romCopy of
         * the file and never an inflate, and allocates nothing - there is no
         * window there to record. */
        sl_lw = sl_load_window_open(SL_LW_NO_BANK, SL_LW_FROM_CALLER, 0,
                                    (int) sl_lw_latch, (unsigned) bytes,
                                    ptrdata);
#endif
        if (!file_resource_table[index].hw_address)
        {
            info->rom_remaining = bytes;
            resource_load_from_indy(ptrdata, bytes, &file_resource_table[index], &resource_lookup_data_array[index]);
        }
        else
        {
            info->rom_remaining = bytes;
            //fix a1/a0 inversion by manual pointer "info"
            load_resource(ptrdata, bytes, &file_resource_table[index], &resource_lookup_data_array[index]);
        }
#ifndef __sgi
        sl_load_window_close(sl_lw, (int) info->poolRemaining);
#endif
    }
    else
    {
        if (!file_resource_table[index].hw_address)
        {
            resource_load_from_indy(ptrdata, 0, &file_resource_table[index], &resource_lookup_data_array[index]);
        }
        else
        {
            load_resource(ptrdata, 0, &file_resource_table[index], &resource_lookup_data_array[index]);
        }
    }

    return ptrdata;
}






s32 get_pc_remaining_buffer_for_index(s32 index)
{
    return resource_lookup_data_array[index].poolRemaining;
}


s32 get_rom_remaining_buffer_for_index(s32 index)
{
    return resource_lookup_data_array[index].rom_remaining;
}


void fileSetSize(s32 filenum, u8* ptr, u32 size, s32 reallocate)
{
    resource_lookup_data_array[filenum].poolRemaining = size;
    resource_lookup_data_array[filenum].rom_remaining = size;
    if (reallocate != 0)
    {
        mempAddEntryOfSizeToBank(ptr, resource_lookup_data_array[filenum].poolRemaining, MEMPOOL_STAGE);
    }
}


s32 get_pc_buffer_remaining_value(u8 *name)
{
    int index;

    index = fileGetIndex(name);
    return resource_lookup_data_array[index].poolRemaining;
}


void obBlankResourcesLoadedInBank(u8 bank)
{
    int i;
    for (i = 1; i < file_entry_max; i++) {
        if (resource_lookup_data_array[i].loaded_bank <= bank) {
            resource_lookup_data_array[i].loaded_bank = '\0';
        }
        if (bank == 4) {
            resource_lookup_data_array[i].poolRemaining = 0;
        }
    }
}

void obBlankResourcesInBank5(void) {
  obBlankResourcesLoadedInBank(MEMPOOL_ME);
}




s32 fileGetIndex(char *resname) /* Sightline: match the ob.h declaration; identical codegen */
{
    s32 i;
    s32 stack;
    s32 size;
    struct resource_lookup_data_entry *lookup;

    for (i = 1; i < file_entry_max; i++)
    {
        if (file_resource_table[i].filename != NULL)
        {
            if (strcmp(resname, file_resource_table[i].filename) == 0)
            {
                return i;
            }
        }
    }
    
    i = file_entry_max;
    
    //too many files exist
    if (i >= OBJ_INDEX_MAX)
    {
        return 0;
    }
    
    file_entry_max++;

    if (indycommHostCheckFileExists(resname, &size) == 0)
    {
        return 0;
    }

    file_resource_table[i].index = i; // offset 0
    file_resource_table[i].filename = resname;  // offset 4

    lookup = &resource_lookup_data_array[i];
    
    if(1);

    lookup->unk_11 = 0;
    file_resource_table[i].hw_address = 0;  // offset 8
    lookup->rom_size = 0;
    lookup->poolRemaining = 0;
    lookup->pc_size = ALIGN16_a(size);
    lookup->rom_remaining = 0;
    lookup->loaded_bank = 0;

    return i;
}





void removed_handle_filetable_entry(u32 index)
{
    return;
}

void removed_loop_handle_filetable_entries(void)
{
    int i;
    for (i = 1; (i < file_entry_max); i++)
    {
        removed_handle_filetable_entry(i);
    }
}

void removed_loop_filetableentries(void)
{
    int i;

    for (i = 1; (i < file_entry_max); i++)
    {
        ;
    }
}




// removed
void sub_GAME_7F0BD410(void)
{
    s32 i;

    for (i = 1; i < file_entry_max; i++)
    {
        // unknown which property is referenced, just need to get the compiler to
        // correctly reference the parent object.
        if (resource_lookup_data_array[i].poolRemaining)
        {
            // removed
        }    
    }
}



