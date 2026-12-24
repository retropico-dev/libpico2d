// Created by cpasjuste on 01/06/23.
//

#include <cstring>
#include <algorithm>
#include <map>
#include "platform.h"
#include "ff.h"
#include "diskio.h"
#include "io.h"
#ifdef LINUX
#include <chrono>
static uint64_t now_us() {
    return (uint64_t) std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
#else
#include "pico/time.h"
static uint64_t now_us() { return time_us_64(); }
#endif


#ifndef FLASH_SECTOR_SIZE
#define FLASH_SECTOR_SIZE 4096
#endif

#ifndef XIP_BASE
#define XIP_BASE 0
#endif

using namespace p2d;

// the sector window ends the structure and has room for the flash's 4 KB sectors: the sd card's are 512
// bytes, the rest of its window is never used (3.5 KB). FatFs must not touch more than SS(fs) bytes of it:
// ff.c is changed for that where it clears the window (sync_fs, dir_clear), keep it when updating FatFs
static_assert(offsetof(FATFS, win) + FF_MAX_SS + 8 >= sizeof(FATFS), "win must be the last member");
alignas(FATFS) static uint8_t sd_fs_mem[offsetof(FATFS, win) + FF_MIN_SS];
static FATFS &sd_fs = *reinterpret_cast<FATFS *>(sd_fs_mem);
static FATFS flash_fs;
static bool io_initialised = false;
static bool sd_initialised = false;
static std::vector<void *> open_files;
std::map<std::string, Io::FileBuffer> buf_files; // TODO: refactor/remove this

void Io::init() {
    if (io_initialised) return;
    io_initialised = true;

    // init sdcard
    printf("Io: mounting sdcard fs...\r\n");
    auto res = f_mount(&sd_fs, "sd:", 1);
    if (res != FR_OK) {
        printf("Io: failed to mount sdcard filesystem! (%i)\r\n", res);
#if defined(LINUX) || defined(FORCE_FORMAT_SD)
        if (res == FR_NO_FILESYSTEM) {
            printf("Io: no filesystem found on sdcard, formatting...\r\n");
            format(Device::Sd);
        }
#endif
    } else {
        printf("Io: mounted sdcard fs on \"sd:\" (%s)\r\n",
               io_sdcard_get_size_string().c_str());
    }

    // mount flash fs
    printf("Io: mounting flash fs...\r\n");
    res = f_mount(&flash_fs, "flash:", 1);
    if (res != FR_OK) {
        printf("Io: failed to mount flash filesystem! (%i)\r\n", res);
        if (res == FR_NO_FILESYSTEM) {
            printf("Io: no filesystem found on flash, formatting...\r\n");
            format(Device::Flash);
        }
    } else {
        printf("Io: mounted flash fs on \"flash:\" (%s)\r\n",
               io_flash_get_size_string().c_str());
    }

    // map "romfs" (resources) if available
    if (load_romfs) {
        load_romfs();
    }
}

void Io::exit() {
    printf("Io::~Io()\r\n");

    if (sd_initialised) {
        if (FatFs::is_files_open()) {
            FatFs::close_open_files();
        }

        f_unmount("sd:");
        io_sdcard_exit();

        f_unmount("flash:");
        io_flash_exit();
    }
}

bool Io::isAvailable(const Io::Device &device) {
    if (device == Device::Flash) return true;
    return sd_initialised;
}

bool Io::create(const std::string &path) {
    FRESULT fr = {};
    const char *p;
    char *temp;

    // add "/"
    std::string newPath = path;
    if (newPath[newPath.size() - 1] != '/') {
        newPath = newPath + "/";
    }

    temp = static_cast<char *>(calloc(1, strlen(newPath.c_str()) + 1));
    p = newPath.c_str();

    while ((p = strchr(p, '/')) != nullptr) {
        if (p != newPath.c_str() && *(p - 1) == '/') {
            p++;
            continue;
        }
        memcpy(temp, newPath.c_str(), p - newPath.c_str());
        temp[p - newPath.c_str()] = '\0';
        p++;
        fr = f_mkdir(temp);
        if (fr != FR_OK && fr != FR_EXIST) {
            break;
        }
    }

    free(temp);

    //if (core1_pause_needed) p2d_display_resume();

    return fr == FR_OK || fr == FR_EXIST;
}

bool Io::rename(const std::string &old_name, const std::string &new_name) {
    return f_rename(old_name.c_str(), new_name.c_str()) == FR_OK;
}

bool Io::remove(const std::string &path) {
    auto it = buf_files.find(path);
    if (it != buf_files.end()) {
        buf_files.erase(it);
        return true;
    }

    return FatFs::remove_file(path);
}

bool Io::directoryExists(const std::string &path) {
    FILINFO info;
    return f_stat(path.c_str(), &info) == FR_OK && (info.fattrib & AM_DIR);
}

bool Io::fileExists(const std::string &path) {
    return FatFs::file_exists(path) || buf_files.find(path) != buf_files.end();
}

bool Io::format(const Io::Device &device) {
    FRESULT res;
    MKFS_PARM opts{.fmt = FM_ANY | FM_SFD};
    std::string path = device == Device::Flash ? "flash:" : "sd:";
    uint32_t sector_size = device == Device::Flash ? FLASH_SECTOR_SIZE : FF_MIN_SS;
    auto fs = device == Device::Flash ? &flash_fs : &sd_fs;

    printf("Io::format: formatting drive \"%s\"...\r\n", path.c_str());

    res = f_mkfs(path.c_str(), &opts, fs->win, sector_size);
    if (res != FR_OK) {
        printf("Io::format: format failed! (%i)\r\n", res);
        return false;
    }
    if (device == Device::Flash) flashIdleEraseRestart();

    res = f_mount(fs, path.c_str(), 1);
    if (res != FR_OK) {
        printf("Io::format: failed to mount filesystem! (%i)\r\n", res);
        return false;
    }

    if (device == Device::Flash) {
        printf("Io: mounted flash fs on \"flash:\" (%s)\r\n",
               io_flash_get_size_string().c_str());
    } else {
        printf("Io: mounted sdcard fs on \"sd:\" (%s)\r\n",
               io_sdcard_get_size_string().c_str());
    }

    return true;
}

static LBA_t clst2sect(FATFS *fs, DWORD clst) {
    clst -= 2;
    if (clst >= fs->n_fatent - 2) return 0;
    return fs->database + (LBA_t) fs->csize * clst;
}

bool Io::copy(const File &src, const File &dst, const CopyProgressCallback &callback, const uint32_t length) {
    int32_t read = 0;
    int32_t offset = 0;

    if (!src.isOpen()) {
        printf("Io::copy: could not open source file\r\n");
        return false;
    }

    if (!dst.isOpen()) {
        printf("Io::copy: could not open destination file\r\n");
        return false;
    }

    const uint32_t srcSize = length && length < src.getLength() ? length : src.getLength();
    const bool toFlash = Utility::startWith(dst.getPath(), "flash:");
    const uint64_t t0 = now_us();
    if (toFlash && !prepareFlashFile(dst, srcSize, callback)) return false;
    const uint64_t t1 = now_us();

    // big chunks: multi-block sd card reads, fewer flash calls (4 KB when memory is short)
    uint32_t chunk = 0x8000;
    auto read_buffer = static_cast<char *>(malloc(chunk));
    if (!read_buffer) read_buffer = static_cast<char *>(malloc(chunk = FLASH_SECTOR_SIZE));
    if (!read_buffer) {
        printf("Io::copy: out of memory\r\n");
        if (toFlash) flashWriteDone();
        return false;
    }

    bool ok = true;
    uint64_t t_read = 0;
    while ((uint32_t) offset < srcSize) {
        const uint64_t tr = now_us();
        read = src.read(offset, srcSize - offset < chunk ? srcSize - offset : chunk, read_buffer);
        t_read += now_us() - tr;
        if (read <= 0) break;
        const int32_t written = dst.write(offset, read, read_buffer);
        if (written != read) {
            // write error or device full: stop (adding -1 to the offset used to loop/corrupt)
            printf("Io::copy: write failed at offset %li (%li/%li bytes)\r\n",
                   (long) offset, (long) written, (long) read);
            ok = false;
            break;
        }
        offset += written;
        if (callback && offset > 0) {
            const float done = static_cast<float>(offset) / static_cast<float>(srcSize);
            callback(static_cast<uint8_t>(toFlash ? 30.0f + done * 70.0f : done * 100.0f));
        }
    }
    if (toFlash) flashWriteDone();
    if (read < 0) {
        printf("Io::copy: read failed at offset %li\r\n", (long) offset);
        ok = false;
    }

    free(read_buffer);
    if (ok && static_cast<uint32_t>(offset) != srcSize) {
        printf("Io::copy: copied %li of %lu bytes\r\n", (long) offset, (unsigned long) srcSize);
        ok = false;
    }

    if (ok) {
        const uint64_t t2 = now_us();
        const float total = (float) (t2 - t0) / 1e6f;
        printf("Io::copy: copied %li bytes in %.1f s (%.0f KB/s): erase %.1f s, sd read %.1f s, flash write %.1f s\r\n",
               (long) offset, (double) total, total > 0 ? (double) ((float) offset / 1024.0f / total) : 0.0,
               (double) ((float) (t1 - t0) / 1e6f), (double) ((float) t_read / 1e6f),
               (double) ((float) (t2 - t1 - t_read) / 1e6f));
    }
    return ok;
}

bool Io::prepareFlashFile(const File &dst, const uint32_t size, const CopyProgressCallback &callback) {
    auto *fp = static_cast<FIL *>(dst.getHandler());
    if (const auto r = f_expand(fp, size, 0); r != FR_OK) {
        printf("Io: ERROR: could not put file in contiguous data area in flash (FRESULT: %i)\r\n", r);
        return false;
    }
    // f_expand (prepare only) leaves the area's first cluster as the next one to allocate
    FATFS *fs = fp->obj.fs;
    const DWORD first = fs->last_clst + 1;
    const uint32_t clusterBytes = (uint32_t) fs->csize * FLASH_SECTOR_SIZE;
    const uint32_t clusters = (size + clusterBytes - 1) / clusterBytes;
    if (clusters && first >= 2 && first + clusters <= fs->n_fatent) {
        io_flash_pre_erase((uint32_t) clst2sect(fs, first), clusters * fs->csize,
                           [&](const uint32_t done, const uint32_t total) {
                               if (callback) callback(static_cast<uint8_t>((uint64_t) done * 30 / total));
                           });
    }
    return true;
}

void Io::flashWriteDone() {
    io_flash_pre_erase_end();
}

static uint32_t s_idle_block;       // next block to look at (index from the first data block)
static uint32_t s_idle_quiet;       // blocks looked at in a row with nothing to erase
static bool s_idle_done;            // a whole pass found nothing: wait for a restart
static uint32_t s_idle_erased;      // blocks erased since the restart (log)

void Io::flashIdleEraseRestart() {
    s_idle_done = false;
    s_idle_quiet = 0;
}

bool Io::flashIdleErase() {
    FATFS *fs = &flash_fs;
    if (s_idle_done || !fs->fs_type || fs->wflag) return false;    // not mounted / FAT changes not written yet
    constexpr uint32_t BLOCK = 0x10000;
    const uint32_t cbytes = (uint32_t) fs->csize * FLASH_SECTOR_SIZE;
    const uint32_t data_start = FLASH_TARGET_OFFSET_FATFS + (uint32_t) fs->database * FLASH_SECTOR_SIZE;
    const uint32_t data_end = data_start + (uint32_t) (fs->n_fatent - 2) * cbytes;
    const uint32_t first = (data_start + BLOCK - 1) & ~(BLOCK - 1);
    const uint32_t blocks = data_end > first ? (data_end - first) / BLOCK : 0;
    if (!blocks) {
        s_idle_done = true;
        return false;
    }
    for (int n = 0; n < 4; n++) {      // a few blocks per call: each check reads 64 KB of flash
        if (s_idle_quiet >= blocks) {
            s_idle_done = true;
            if (s_idle_erased) printf("Io: flash free space erased in the background (%lu blocks of 64 KB)\r\n",
                                      (unsigned long) s_idle_erased);
            s_idle_erased = 0;
            return false;
        }
        const uint32_t blk = first + (s_idle_block % blocks) * BLOCK;
        s_idle_block = (s_idle_block + 1) % blocks;
        // only blocks entirely made of free clusters
        bool free = true;
        for (uint32_t a = blk; a < blk + BLOCK && free; a += FLASH_SECTOR_SIZE) {
            const DWORD c = 2 + (a - data_start) / cbytes;
            free = f_cluster_status(fs, c) == 0;
        }
        if (free && io_flash_erase_block_if_used(blk)) {
            s_idle_quiet = 0;
            s_idle_erased++;
            return true;
        }
        s_idle_quiet++;
    }
    return true;
}

bool Io::copy(const std::string &src, const std::string &dst, const CopyProgressCallback &callback,
              const uint32_t length) {
    const auto srcFile = File{src, File::OpenMode::Read};
    if (!srcFile.isOpen()) {
        printf("Io::copy: could not open file for reading: %s\r\n", srcFile.getPath().c_str());
        return false;
    }

    const auto dstFile = File{dst, File::OpenMode::Write};
    if (!dstFile.isOpen()) {
        printf("Io::copy: could not open file for writing: %s\r\n", dstFile.getPath().c_str());
        return false;
    }

    return copy(srcFile, dstFile, callback, length);
}

std::vector<Io::File::Info>
Io::getList(const std::string &path, std::function<bool(const File::Info &)> const &filter) {
    std::vector<File::Info> ret;

    FatFs::list_files(path, [&ret, &filter](File::Info &file) {
        if (!filter || filter(file))
            ret.push_back(file);
    });

    for (auto &buf_file: buf_files) {
        auto slash_pos = buf_file.first.find_last_of('/');

        bool match;
        if (slash_pos == std::string::npos) // file in root
            match = path.empty() || path == "/";
        else {
            if (!path.empty() && path.back() == '/') // path has trailing slash
                match = buf_file.first.substr(0, slash_pos + 1) == path;
            else
                match = buf_file.first.substr(0, slash_pos) == path;
        }

        if (match) {
            File::Info info = {};
            info.name = buf_file.first.substr(slash_pos == std::string::npos ? 0 : slash_pos + 1);
            info.size = buf_file.second.length;
            ret.push_back(info);
        }
    }

    return ret;
}

// TODO: handle directories ?
Io::ListBuffer in_ram(Io::getBufferedList)(const std::string &path, uint32_t flashOffset) {
#ifdef LINUX
    Io::ListBuffer listBuffer;

    auto list = Io::getList(path);
    for (auto &file: list) {
        if (file.flags & Io::File::Flags::Directory) continue;
        if (listBuffer.count >= sizeof(listBuffer.data_list) / IO_MAX_PATH) break;
        strncpy(listBuffer.data_list[listBuffer.count], file.name.c_str(), IO_MAX_PATH - 1);
        listBuffer.data_size += IO_MAX_PATH;
        listBuffer.count++;
    }

    listBuffer.data = (uint8_t *) &listBuffer.data_list;

    return listBuffer;
#else
    // static: 4 KB would overflow core 0's 4 KB stack (scratch Y) into core 1's
    static char buffer[FLASH_SECTOR_SIZE / IO_MAX_PATH][IO_MAX_PATH];
    uint32_t maxFilesPerWrite = FLASH_SECTOR_SIZE / IO_MAX_PATH;
    uint32_t offset = flashOffset;
    uint32_t count = 0, currentFile = 0;
    ListBuffer listBuffer;


    FatFs::list_files(path, [&count, &currentFile, &offset, &maxFilesPerWrite](File::Info &file) {
        if (!(file.flags & File::Flags::Directory)) {
            strncpy(buffer[currentFile], file.name.c_str(), IO_MAX_PATH - 1);
            count++;
            currentFile++;
            if (currentFile == maxFilesPerWrite) {
                io_flash_write_sector(offset, (const uint8_t *) buffer);
                offset += FLASH_SECTOR_SIZE;
                currentFile = 0;
            }
        }
    });

    // flash remaining
    if (currentFile > 0) {
        io_flash_write_sector(offset, (const uint8_t *) buffer);
        offset += FLASH_SECTOR_SIZE;
    }

    listBuffer.data_size = offset - flashOffset;
    listBuffer.data = (uint8_t *) (XIP_BASE + flashOffset);
    listBuffer.count = (int) count;

    return listBuffer;
#endif
}

///
/// Io::File functions
///

bool Io::File::open(const uint8_t *b, uint32_t b_len) {
    close();

    this->buf = b;
    this->buf_len = b_len;
    return true;
}

bool Io::File::open(const std::string &path, int mode) {
    close();

    // check for buffer
    auto it = buf_files.find(path);

    if (!(mode & OpenMode::Write) && it != buf_files.end()) {
        buf = it->second.ptr;
        buf_len = it->second.length;
        return true;
    }

    p_fh = Io::FatFs::open_file(path, mode);

#ifndef LINUX
    // allow accessing raw flash file at correct offset when opened in read mode
    // flash files are read through XIP (cores run roms in place): only possible when the
    // file data is contiguous, which Io::copy guarantees (f_expand) but nothing else does
    if (p_fh && !(mode & OpenMode::Write) && Utility::startWith(path, "flash:")) {
        FIL *fp = (FIL *) p_fh;
        const FSIZE_t size = fp->obj.objsize;
        bool contiguous = size > 0;
        const FSIZE_t clusterBytes = (FSIZE_t) fp->obj.fs->csize * FLASH_SECTOR_SIZE;
        if (contiguous && size > clusterBytes) {
            // f_lseek follows the cluster chain: the last cluster must be first + n - 1 (seeking to
            // the end: at a cluster boundary FatFs stays on the previous cluster, i.e. the last one)
            contiguous = f_lseek(fp, size) == FR_OK
                         && fp->clust == fp->obj.sclust + (DWORD) ((size - 1) / clusterBytes);
            f_lseek(fp, 0);
        }
        if (contiguous) {
            uint32_t sector = clst2sect(fp->obj.fs, fp->obj.sclust);
            buf = (const uint8_t *) (XIP_BASE + FLASH_TARGET_OFFSET_FATFS + (sector * FLASH_SECTOR_SIZE));
            buf_len = size;
        } else if (size > 0) {
            printf("Io::File::open: %s is fragmented, not memory mapped\r\n", path.c_str());
        }
    }
#else
    // no memory mapped flash on Linux: flash files opened for reading are read in memory, so getPtr()
    // works as on the Pico (the cores run the rom the ui copied to flash:/rom/ in place)
    if (p_fh && !(mode & OpenMode::Write) && Utility::startWith(path, "flash:")) {
        FIL *fp = (FIL *) p_fh;
        const FSIZE_t size = f_size(fp);
        UINT n = 0;
        m_data.resize(size);
        if (size > 0 && f_read(fp, m_data.data(), (UINT) size, &n) == FR_OK && n == size) {
            buf = m_data.data();
            buf_len = (uint32_t) size;
        } else {
            std::vector<uint8_t>().swap(m_data);
        }
        f_lseek(fp, 0);
    }
#endif

    return p_fh != nullptr;
}

int32_t Io::File::read(uint32_t offset, uint32_t length, char *buffer) const {
    if (buf) {
        if (offset >= buf_len) return 0;
        auto len = std::min(length, buf_len - offset);
        memcpy(buffer, buf + offset, len);
        return (int32_t) len;
    }

    if (!p_fh) return -1;
    return Io::FatFs::read_file(p_fh, offset, length, buffer);
}

int32_t Io::File::write(uint32_t offset, uint32_t length, const char *buffer) const {
    if (!p_fh) return -1;
    return Io::FatFs::write_file(p_fh, offset, length, buffer);
}

bool Io::File::close() {
    buf = nullptr;
#ifdef LINUX
    std::vector<uint8_t>().swap(m_data);
#endif

    if (!p_fh) return true;

    const bool ok = Io::FatFs::close_file(p_fh) == 0;
    p_fh = nullptr;
    return ok;
}

uint32_t Io::File::getLength() const {
    if (buf) return buf_len;
    return p_fh ? FatFs::get_file_length(p_fh) : 0;
}

void Io::File::addBufferFile(const std::string &path, const uint8_t *ptr, uint32_t len) {
    const Io::FileBuffer fb = Io::FileBuffer{ptr, len};
    buf_files.emplace(path, fb);
}

///
/// FatFs high level io functions
///

void *Io::FatFs::open_file(const std::string &path, int mode) {
    FIL *f = new FIL();
    BYTE ff_mode = 0;

    if (mode & File::OpenMode::Read)
        ff_mode |= FA_READ;
    if (mode & File::OpenMode::Write)
        ff_mode |= FA_WRITE;
    if (mode == File::OpenMode::Write)
        ff_mode |= FA_CREATE_ALWAYS;

    FRESULT r = f_open(f, path.c_str(), ff_mode);
    if (r == FR_OK) {
        open_files.push_back(f);
        return f;
    }

    delete f;
    return nullptr;
}

int32_t Io::FatFs::read_file(void *fh, uint32_t offset, uint32_t length, char *buffer) {
    FRESULT r = FR_OK;
    FIL *f = (FIL *) fh;

    if (offset != f_tell(f))
        r = f_lseek(f, offset);

    if (r == FR_OK) {
        unsigned int bytes_read;
        r = f_read(f, buffer, length, &bytes_read);
        if (r == FR_OK) {
            return (int32_t) bytes_read;
        }
    }

    return -1;
}

int32_t Io::FatFs::write_file(void *fh, uint32_t offset, uint32_t length, const char *buffer) {
    FRESULT r = FR_OK;
    FIL *f = (FIL *) fh;

    if (offset != f_tell(f))
        r = f_lseek(f, offset);

    if (r == FR_OK) {
        unsigned int bytes_written;
        r = f_write(f, buffer, length, &bytes_written);
        if (r == FR_OK) {
            return (int32_t) bytes_written;
        }
    }

    return -1;
}

int32_t Io::FatFs::close_file(void *fh) {
    FRESULT r;

    r = f_close((FIL *) fh);

    for (auto it = open_files.begin(); it != open_files.end(); ++it) {
        if (*it == fh) {
            open_files.erase(it);
            break;
        }
    }

    delete (FIL *) fh;
    return r == FR_OK ? 0 : -1;
}

uint32_t Io::FatFs::get_file_length(void *fh) {
    const auto f = static_cast<FIL *>(fh);
    return f_size(f);
}

void Io::FatFs::list_files(const std::string &path, std::function<void(File::Info &)> callback) {
    DIR dir;

    if (f_opendir(&dir, path.c_str()) != FR_OK)
        return;

    FILINFO ent;

    while (f_readdir(&dir, &ent) == FR_OK && ent.fname[0]) {
        File::Info info{
            .name = ent.fname,
            .flags = 0,
            .size = ent.fsize
        };

        if (ent.fattrib & AM_DIR)
            info.flags |= File::Flags::Directory;

        callback(info);
    }

    f_closedir(&dir);
}

bool Io::FatFs::file_exists(const std::string &path) {
    FILINFO info;
    return f_stat(path.c_str(), &info) == FR_OK && !(info.fattrib & AM_DIR);
}

bool Io::FatFs::remove_file(const std::string &path) {
    const bool ok = f_unlink(path.c_str()) == FR_OK;
    if (ok && Utility::startWith(path, "flash:")) flashIdleEraseRestart();   // freed space to erase
    return ok;
}

bool Io::FatFs::is_files_open() {
    return open_files.size() > 0;
}

void Io::FatFs::close_open_files() {
    while (!open_files.empty()) close_file(open_files.back());
}

///
/// FatFs low level io functions
///

DSTATUS disk_initialize(BYTE drv) {
    //printf("disk_initialize: %i\r\n", drv);
    if (drv == Io::Device::Sd) {
        if (sd_initialised) return RES_OK;
        sd_initialised = io_sdcard_init();
        return sd_initialised ? RES_OK : STA_NOINIT;
    }

    // flash always available...
    io_flash_init();
    return RES_OK;
}

DSTATUS disk_status(BYTE drv) {
    //printf("disk_status: %i\r\n", drv);
    if (drv == Io::Device::Sd) {
        return sd_initialised ? RES_OK : STA_NOINIT;
    }

    // flash always available...
    return RES_OK;
}

DRESULT disk_read(BYTE drv, BYTE *buff, LBA_t sector, UINT count) {
    //printf("disk_read: %i\r\n", drv);
    if (drv == Io::Device::Sd) {
        return io_sdcard_read(sector, 0, buff, FF_MIN_SS * count)
               == int32_t(FF_MIN_SS * count)
                   ? RES_OK
                   : RES_ERROR;
    }

    return io_flash_read(sector, 0, buff, FLASH_SECTOR_SIZE * count)
           == int32_t(FLASH_SECTOR_SIZE * count)
               ? RES_OK
               : RES_ERROR;
}

DRESULT disk_write(BYTE drv, const BYTE *buff, LBA_t sector, UINT count) {
#if 0
    printf("disk_write: %i, address: 0x%08lx\r\n", drv,
           XIP_BASE + FLASH_TARGET_OFFSET_FATFS + ( sector * FLASH_SECTOR_SIZE));
#endif
    if (drv == Io::Device::Sd) {
        return io_sdcard_write(sector, 0, buff, FF_MIN_SS * count)
               == int32_t(FF_MIN_SS * count)
                   ? RES_OK
                   : RES_ERROR;
    }

    return io_flash_write(sector, 0, buff, FLASH_SECTOR_SIZE * count)
           == int32_t(FLASH_SECTOR_SIZE * count)
               ? RES_OK
               : RES_ERROR;
}

DRESULT disk_ioctl(BYTE drv, BYTE cmd, void *buff) {
    //printf("disk_ioctl: drv: %i, cmd: %i\r\n", drv, cmd);
    uint16_t block_size;
    uint32_t num_blocks;

    switch (cmd) {
        case CTRL_SYNC:
            return RES_OK;
        case GET_SECTOR_COUNT:
            if (drv == Io::Device::Sd) {
                io_sdcard_get_size(block_size, num_blocks);
            } else {
                io_flash_get_size(block_size, num_blocks);
            }
            *(LBA_t *) buff = num_blocks;
            return RES_OK;
        case GET_SECTOR_SIZE:
            *(WORD *) buff = drv == Io::Device::Sd ? FF_MIN_SS : FLASH_SECTOR_SIZE;
            return RES_OK;
        case GET_BLOCK_SIZE:
            *(DWORD *) buff = 1;
            return RES_OK;
        default:
            break;
    }

    return RES_PARERR;
}
