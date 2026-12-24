//
// Created by cpasjuste on 01/06/23.
//

#ifndef PICO2D_IO_H
#define PICO2D_IO_H

#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include "utility.h"
#include "flash.h"
#include "sdcard.h"
#include "romfs.h"
#ifdef LINUX
#include <cstring>
#endif

// 16MB flash: 6MB for bootloader/apps/cache, 10MB for fatfs "user" data/cache
// set by CMake (PICO2D_FLASH_OFFSET_CACHE / PICO2D_FLASH_OFFSET_FATFS)
#ifndef FLASH_TARGET_OFFSET_CACHE
#define FLASH_TARGET_OFFSET_CACHE ((1024 * 1024) * 5)   // raw area, up to the FatFs
#endif
#ifndef FLASH_TARGET_OFFSET_FATFS
#define FLASH_TARGET_OFFSET_FATFS ((1024 * 1024) * 6)   // fatfs flash ("flash:"), up to the end
#endif

#ifndef FLASH_SECTOR_SIZE
#define FLASH_SECTOR_SIZE 4096
#endif

#define IO_MAX_FILES 2048
#define IO_MAX_PATH 128

namespace p2d {
    class Io {
    public:
        using CopyProgressCallback = std::function<void(uint8_t)>;

        enum Device {
            Sd = 0,
            Flash = 1,
            //Ram
        };

        struct FileBuffer {
            const uint8_t *ptr{};
            uint32_t length{};
        };

        struct ListBuffer {
            uint8_t *data = nullptr;
            uint32_t data_size = 0;
            uint16_t count = 0;
#ifdef LINUX
            char data_list[4096][IO_MAX_PATH]{};
#endif

            void copy(ListBuffer *listBuffer) {
#ifdef LINUX
                memcpy(listBuffer->data_list, data_list, sizeof(data_list));
                listBuffer->data = (uint8_t *) &listBuffer->data_list;
                listBuffer->data_size = data_size;
                listBuffer->count = count;
#else
                listBuffer->data = data;
                listBuffer->data_size = data_size;
                listBuffer->count = count;
#endif
            }

            [[nodiscard]] char *at(int idx) const {
#ifdef LINUX
                return (char *) data_list[idx];
#else
                return (char *) &data[idx * IO_MAX_PATH];
#endif
            }
        };

        class File final {
        public:
            enum OpenMode {
                Read = 1 << 0,
                Write = 1 << 1
            };

            enum Flags {
                Directory = 1
            };

            struct Info {
                std::string name;
                int flags;
                uint32_t size;
            };

            File() = default;

            explicit File(const std::string &path, int mode = OpenMode::Read) {
                m_path = path;
                m_name = Utility::baseName(m_path);
                open(path, mode);
            }

            File(const std::string &path, const uint8_t *buf, uint32_t buf_len) {
                m_path = path;
                m_name = Utility::baseName(m_path);
                open(buf, buf_len);
            }

            File(const File &) = delete;

            File(File &&other) noexcept { *this = std::move(other); }

            ~File() { close(); }

            File &operator=(const File &) = delete;

            File &operator=(File &&other) noexcept {
                if (this != &other) {
                    close();
                    std::swap(m_path, other.m_path);
                    std::swap(m_name, other.m_name);
                    std::swap(p_fh, other.p_fh);
#ifdef LINUX
                    std::swap(m_data, other.m_data);
#endif
                    std::swap(buf, other.buf);
                    std::swap(buf_len, other.buf_len);
                }
                return *this;
            }

            bool open(const std::string &file, int mode = OpenMode::Read);

            bool open(const uint8_t *buf, uint32_t buf_len);

            int32_t read(uint32_t offset, uint32_t length, char *buffer) const;

            int32_t write(uint32_t offset, uint32_t length, const char *buffer) const;

            // false: what was still buffered could not be written
            bool close();

            [[nodiscard]] uint32_t getLength() const;

            [[nodiscard]] bool isOpen() const { return buf != nullptr || p_fh != nullptr; }

            [[nodiscard]] const uint8_t *getPtr() const { return buf; };

            [[nodiscard]] std::string getPath() const { return m_path; }

            [[nodiscard]] std::string getName() const { return m_name; }

            [[nodiscard]] void *getHandler() const { return p_fh; }

            static void addBufferFile(const std::string &path, const uint8_t *ptr, uint32_t len);

        private:
            std::string m_path;
            std::string m_name;
            void *p_fh = nullptr;
            const uint8_t *buf = nullptr;
            uint32_t buf_len{};
#ifdef LINUX
            std::vector<uint8_t> m_data;    // flash files: read in memory (no memory mapped flash)
#endif
        };

        static void init();

        static void exit();

        static bool isAvailable(const Device &device);

        static bool create(const std::string &path);

        static bool remove(const std::string &path);

        static bool rename(const std::string &old_name, const std::string &new_name);

        static bool fileExists(const std::string &path);

        static bool directoryExists(const std::string &path);

        // length: copy only the first length bytes of src (0: all of it)
        // a file about to be written to flash: data made contiguous (memory mapped later), and its
        // flash erased up front, in 64 KB blocks (writes then only program). Progress: 0-30 %.
        // Call flashWriteDone() once the data is written.
        static bool prepareFlashFile(const File &dst, uint32_t size, const CopyProgressCallback &callback);

        static void flashWriteDone();

        // Background erase of the flash's free space (call when idle, e.g. no input for a while):
        // erases at most one 64 KB block whose clusters are all free and that isn't blank yet, so a
        // later copy there only programs (about 0.3 s blocked per block erased). Returns true while
        // there may be more to do; flashIdleEraseRestart() after files are deleted.
        static bool flashIdleErase();

        static void flashIdleEraseRestart();

        static bool copy(const File &src, const File &dst,
                         const CopyProgressCallback &callback = nullptr, uint32_t length = 0);

        static bool copy(const std::string &src, const std::string &dst,
                         const CopyProgressCallback &callback = nullptr, uint32_t length = 0);

        static std::vector<File::Info> getList(
            const std::string &path, std::function<bool(const File::Info &)> const &filter = nullptr);

        static ListBuffer getBufferedList(const std::string &path, uint32_t flashOffset);

        static bool format(const Device &device);

        class FatFs {
        public:
            static void *open_file(const std::string &path, int mode);

            static int32_t read_file(void *fh, uint32_t offset, uint32_t length, char *buffer);

            static int32_t write_file(void *fh, uint32_t offset, uint32_t length, const char *buffer);

            static int32_t close_file(void *fh);

            static uint32_t get_file_length(void *fh);

            static void list_files(const std::string &path, std::function<void(File::Info &)> callback);

            static bool file_exists(const std::string &path);

            static bool remove_file(const std::string &path);

            static bool is_files_open();

            static void close_open_files();
        };
    };
}

#endif //PICO2D_IO_H
