#include <stdio.h>
#include <string.h>
#include "lfs.h"
#include "lfs_cli_utils.h"
#include "lfs_file_utils.h"
#include "lfs_log.h"
#include "lfs_port.h"
#include "nrc_storage.h"

/* internal helper: recursive dir removal */
static int lfs_util_remove_dir_recursive(lfs_t *lfs, const char *path);

int lfs_util_ls(lfs_t *lfs, const char *path)
{
    lfs_dir_t dir;
    struct lfs_info info;
    int ret;
    uint32_t total_size = 0;
    uint32_t file_count = 0;

    if (!path) {
        path = "/";
    }

    ret = lfs_dir_open(lfs, &dir, path);
    if (ret < 0) {
        printf("Failed to open directory '%s': %d\n", path, ret);
        return ret;
    }

    printf("%-20s %10s\n", "Name", "Size");
    printf("----------------------------------------\n");

    while (1) {
        ret = lfs_dir_read(lfs, &dir, &info);
        if (ret < 0) {
            printf("Failed to read directory: %d\n", ret);
            lfs_dir_close(lfs, &dir);
            return ret;
        }
        if (ret == 0)
            break;

        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0)
            continue;

        if (info.type == LFS_TYPE_REG) {
            printf("%-20s %10lu bytes\n",
                   info.name, (unsigned long)info.size);
            total_size += info.size;
            file_count++;
        } else if (info.type == LFS_TYPE_DIR) {
            printf("%-20s %10s\n", info.name, "<DIR>");
        }
    }

    lfs_dir_close(lfs, &dir);

    printf("----------------------------------------\n");
    printf("Total: %lu files, %lu bytes\n",
           (unsigned long)file_count, (unsigned long)total_size);

    return 0;
}

int lfs_util_cat(lfs_t *lfs, const char *filename,
         uint32_t offset, uint32_t size)
{
    struct lfs_info info;
    int ret;

    ret = lfs_stat(lfs, filename, &info);
    if (ret < 0) {
        printf("File not found: %s\n", filename);
        return ret;
    }

    if (offset >= info.size) {
        printf("Offset exceeds file size (%lu >= %lu)\n",
               (unsigned long)offset, (unsigned long)info.size);
        return -1;
    }

    if (size == 0 || offset + size > info.size) {
        size = info.size - offset;
    }

    printf("File: %s (offset: %lu, size: %lu/%lu bytes)\n",
           filename,
           (unsigned long)offset,
           (unsigned long)size,
           (unsigned long)info.size);
    printf("----------------------------------------\n");

    /* 이미 lfs_file_print_data가 있으니 그걸 활용하는 게 깔끔 */
    ret = lfs_file_print_data(lfs,
                  filename,
                  LFS_PRINT_HEX | LFS_PRINT_STRING,
                  offset,
                  size);
    if (ret < 0) {
        printf("Failed to print file data: %d\n", ret);
    }

    return ret;
}

static int lfs_util_remove_dir_recursive(lfs_t *lfs, const char *path)
{
    lfs_dir_t dir;
    struct lfs_info info;
    int ret;

    ret = lfs_dir_open(lfs, &dir, path);
    if (ret < 0) {
        printf("Failed to open dir '%s': %d\n", path, ret);
        return ret;
    }

    while (1) {
        ret = lfs_dir_read(lfs, &dir, &info);
        if (ret < 0) {
            printf("Failed to read dir '%s': %d\n", path, ret);
            lfs_dir_close(lfs, &dir);
            return ret;
        }
        if (ret == 0)
            break;

        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0)
            continue;

        char child_path[512];
        snprintf(child_path, sizeof(child_path),
             "%s/%s", path, info.name);

        if (info.type == LFS_TYPE_DIR) {
            ret = lfs_util_remove_dir_recursive(lfs, child_path);
            if (ret < 0) {
                lfs_dir_close(lfs, &dir);
                return lfs_port_recover(ret);
            }
        } else {
            ret = lfs_port_write_gate();
            if (!ret)
                ret = lfs_remove(lfs, child_path);
            if (ret < 0) {
                printf("Failed to remove file '%s': %d\n",
                       child_path, ret);
                lfs_dir_close(lfs, &dir);
                return lfs_port_recover(ret);
            }
        }
    }

    lfs_dir_close(lfs, &dir);

    ret = lfs_port_write_gate();
    if (!ret)
        ret = lfs_port_recover(lfs_remove(lfs, path));
    if (ret < 0) {
        printf("Failed to remove dir '%s': %d\n", path, ret);
    }
    return ret;
}

int lfs_util_rm(lfs_t *lfs, const char *name, bool recursive)
{
    struct lfs_info info;
    int ret;

    ret = lfs_port_write_gate();
    if (ret < 0) {
        printf("remount pending: files open\n");
        return ret;
    }
    ret = lfs_stat(lfs, name, &info);
    if (ret < 0) {
        printf("'%s' not found: %d\n", name, ret);
        return ret;
    }

    if (info.type == LFS_TYPE_DIR) {
        if (!recursive) {
            printf("'%s' is a directory (use recursive option)\n", name);
            return -1;
        }
        return lfs_util_remove_dir_recursive(lfs, name);
    } else {
        ret = lfs_port_recover(lfs_remove(lfs, name));
        if (ret < 0) {
            printf("Failed to remove file '%s': %d\n", name, ret);
        }
        return ret;
    }
}

int lfs_util_format(lfs_t *lfs)
{
    lfs_dir_t dir;
    struct lfs_info info;
    int ret;
    uint32_t deleted_count = 0;

    ret = lfs_port_write_gate();
    if (ret < 0) {
        printf("remount pending: files open\n");
        return ret;
    }
    ret = lfs_dir_open(lfs, &dir, "/");
    if (ret < 0) {
        printf("Failed to open root dir: %d\n", ret);
        return ret;
    }

    printf("Formatting filesystem...\n");

    while (1) {
        ret = lfs_dir_read(lfs, &dir, &info);
        if (ret < 0) {
            printf("Failed to read directory: %d\n", ret);
            lfs_dir_close(lfs, &dir);
            return ret;
        }
        if (ret == 0)
            break;

        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0)
            continue;

        if (info.type == LFS_TYPE_DIR) {
            ret = lfs_util_remove_dir_recursive(lfs, info.name);
        } else {
            ret = lfs_port_write_gate();
            if (!ret)
                ret = lfs_remove(lfs, info.name);
        }

        if (ret < 0) {
            printf("Failed to remove '%s': %d\n", info.name, ret);
            /* no further write before the remount, which waits for the dir */
            if (ret == LFS_ERR_NOSPC || ret == LFS_ERR_CORRUPT)
                break;
        } else {
            deleted_count++;
        }
    }

    lfs_dir_close(lfs, &dir);
    lfs_port_recover(ret);

    printf("Format complete. %lu items deleted.\n",
           (unsigned long)deleted_count);

    return 0;
}

int lfs_util_cat_raw(lfs_t *lfs, const char *filename,
                     uint32_t offset, uint32_t size)
{
    struct lfs_info info;
    uint8_t chunk[256];
    uint32_t end, base;
    lfs_ssize_t got;
    int ret;

    ret = lfs_stat(lfs, filename, &info);
    if (ret < 0) {
        printf("File not found: %s\n", filename);
        return ret;
    }
    if (offset > info.size)
        offset = info.size;
    end = (size == 0 || size > info.size - offset) ? info.size : offset + size;
    printf("File: %s (offset: %lu, size: %lu/%lu bytes)\n", filename,
           (unsigned long)offset, (unsigned long)(end - offset), (unsigned long)info.size);
    printf("Offset   : 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F | ASCII\n");

    for (base = offset; base < end; base += (uint32_t)got) {
        uint32_t n = (end - base > sizeof(chunk)) ? sizeof(chunk) : (end - base);

        got = lfs_file_read_at(lfs, filename, base, chunk, n);
        if (got <= 0) {
            printf("Read failed at %lu: %d\n", (unsigned long)base, (int)got);
            return got < 0 ? (int)got : LFS_ERR_IO;
        }
        for (uint32_t i = 0; i < (uint32_t)got; i += 16) {
            uint32_t row = ((uint32_t)got - i > 16) ? 16 : ((uint32_t)got - i);

            printf("%08lX : ", (unsigned long)(base + i));
            for (uint32_t j = 0; j < 16; j++) {
                if (j < row)
                    printf("%02X ", chunk[i + j]);
                else
                    printf("   ");
            }
            printf("| ");
            for (uint32_t j = 0; j < row; j++)
                printf("%c", (chunk[i + j] >= 32 && chunk[i + j] <= 126) ? chunk[i + j] : '.');
            printf("\n");
        }
    }
    return 0;
}

int lfs_util_df(lfs_t *lfs)
{
    uint32_t used, total, bs = lfs->cfg->block_size;
    int ret = lfs_file_fs_usage(lfs, &used, &total);

    if (ret < 0) {
        printf("Failed to get usage: %d\n", ret);
        return ret;
    }
    printf("blocks : %lu used / %lu total, %lu free (%lu B each)\n",
           (unsigned long)used, (unsigned long)total,
           (unsigned long)(total - used), (unsigned long)bs);
    printf("bytes  : %lu used / %lu total, %lu free\n",
           (unsigned long)(used * bs), (unsigned long)(total * bs),
           (unsigned long)((total - used) * bs));
    return 0;
}

typedef struct {
    uint32_t count;
    uint32_t skip;
} rlog_print_t;

static bool rlog_count_cb(void *ctx, const lfs_rlog_hdr_t *hdr, const uint8_t *data)
{
    (void)hdr;
    (void)data;
    ((rlog_print_t *)ctx)->count++;
    return true;
}

static bool rlog_print_cb(void *ctx, const lfs_rlog_hdr_t *hdr, const uint8_t *data)
{
    rlog_print_t *pr = ctx;

    if (pr->skip) {
        pr->skip--;
        return true;
    }
    printf("%u:%lu.%03u type=%u len=%u ", hdr->boot, (unsigned long)(hdr->time_ms / 1000),
           (unsigned)(hdr->time_ms % 1000), hdr->type, hdr->len);
    for (uint32_t i = 0; i < hdr->len; i++)
        printf("%02x", data[i]);
    printf("\n");
    pr->count++;
    return true;
}

int lfs_util_rlog(lfs_t *lfs, const char *name, uint8_t files, uint32_t last)
{
    lfs_log_cfg_t log = { name, 1, files };
    uint8_t work[LFS_RLOG_REC_MAX];
    rlog_print_t pr = { 0, 0 };
    int ret;

    if (last) {
        ret = lfs_rlog_foreach(lfs, &log, work, sizeof(work), rlog_count_cb, &pr);
        if (ret < 0) {
            printf("Failed to read %s: %d\n", name, ret);
            return ret;
        }
        pr.skip = pr.count > last ? pr.count - last : 0;
        pr.count = 0;
    }
    ret = lfs_rlog_foreach(lfs, &log, work, sizeof(work), rlog_print_cb, &pr);
    printf("%lu record(s)%s\n", (unsigned long)pr.count, ret < 0 ? ", read failed" : "");
    return ret;
}

int lfs_util_status(void)
{
    static const char *const rname[] = { "user fs", "user nvs", "sys nvs" };
    static const char *const sname[] = { "OK", "RESTORED_FROM_BACKUP", "REFORMATTED_CORRUPT",
                                         "REFORMATTED_GEOMETRY", "GROWN", "MIGRATED" };
    static const char *const bname[] = { "SYNCED", "REBUILDING", "NONE", "FOREIGN" };
    nrc_storage_info_t si;

    printf("%-9s %-21s %-10s %-9s %-8s %s\n", "region", "state", "backup", "mismatch", "crc_err", "events");
    for (int r = 0; r < NRC_STORAGE_REGION_MAX; r++) {
        if (nrc_storage_status((nrc_storage_region_t)r, &si))
            return -1;
        printf("%-9s %-21s %-10s %-9u %-8u", rname[r],
               si.state == NRC_STORAGE_STATE_UNAVAILABLE ? "UNAVAILABLE" :
               si.state < NRC_STORAGE_STATE_MAX ? sname[si.state] : "?",
               si.backup <= NRC_STORAGE_BACKUP_OFF_FOREIGN_DATA ? bname[si.backup] : "?",
               si.mismatch, r == NRC_STORAGE_USER_FS ? si.crc_errors : 0);
        for (int k = 1; k < NRC_STORAGE_STATE_MAX; k++)
            if (si.count[k])
                printf(" %s=%u", sname[k], si.count[k]);
        printf("%s\n", si.this_boot ? " (this boot)" : "");
    }
    return 0;
}
