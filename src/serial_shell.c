#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <string.h>
#include <sys/_intsup.h>
#include "serial_shell.h"
#include "uart.h"
#include "file_operations.h"
#include "fat32.h"
#include "xfer_file.h"
#include "audio_playback.h"

#define SHELL_LINE_MAX 128U
#define SHELL_CHUNK_BYTES 8192U
#define SHELL_LIST_MAX 32U

static uint8_t g_chunk_buf[SHELL_CHUNK_BYTES];
static fat32_dir_entry_t g_entries[SHELL_LIST_MAX];
static char g_line_buf[SHELL_LINE_MAX];
static uint16_t g_line_len = 0U;

/**
 * Helper function that writes a CRLF line ending over UART
 * 
 */
static void uart_write_crlf(void) {
    uart_write_string("\r\n");
}

/**
 * Helper function that writes an unsigned 32 bit decimal value over UART
 * 
 * @param value    value to print
 * 
 */
static void uart_write_u32(uint32_t value) {
    char digits[10];
    uint32_t i = 0;
    if (value == 0U) {
        uart_write_byte('0');
        return;
    }
    while (value > 0U && i < sizeof(digits)) {
        digits[i++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (i > 0U) {
        uart_write_byte((uint8_t)digits[--i]);
    }
}

/**
 * Helper function that parses a decimal string into an unsigned 32 bit integer
 * 
 * @param text         pointer to the null terminated decimal string
 * 
 * @param value_out    pointer to the parsed value written on success
 * 
 */
static bool parse_u32(const char *text, uint32_t *value_out) {
    if (!text || !*text || !value_out) {
        return false;
    }
    uint32_t value = 0U;
    while (*text) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        value = (value * 10U) + (uint32_t)(*text - '0');
        text++;
    }
    *value_out = value;
    return true;
}

/**
 * Returns a mutable pointer to the mounted VBR, cast from fs_get_vbr()
 * 
 */
static info_vbr_t *shell_vbr(void) {
    return (info_vbr_t *)fs_get_vbr();
}

/**
 * Sends a +OK success response over UART with an optional message suffix
 * 
 * @param msg    optional message printed after +OK, or NULL
 * 
 */
static void send_ok(const char *msg) {
    uart_write_string("+OK");
    if (msg && *msg) {
        uart_write_byte(' ');
        uart_write_string(msg);
    }
    uart_write_crlf();
}

/**
 * Sends a -ERR response over UART with an operation name and numeric error code
 * 
 * @param op      pointer to the operation label
 * 
 * @param code    error code printed in decimal
 * 
 */
static void send_err(const char *op, uint32_t code) {
    uart_write_string("-ERR ");
    uart_write_string(op);
    uart_write_byte(' ');
    uart_write_u32(code);
    uart_write_crlf();
}

/**
 * Helper function that checks the filesystem is mounted and sends NOMOUNT error if not
 * 
 */
static bool ensure_mounted(void) {
    if (!fs_is_mounted()) {
        send_err("NOMOUNT", 1U);
        return false;
    }
    return true;
}

/**
 * Handles the LS command by reading the root directory and printing each entry
 * name and file size over UART
 * 
 */
static void cmd_ls(void) {
    if (!ensure_mounted()) {
        return;
    }

    info_vbr_t *vbr = shell_vbr();
    uint32_t num_entries = 0U;
    uint8_t result = fat32_read_root_dir(vbr, g_entries, SHELL_LIST_MAX, &num_entries);
    if (result != FAT32_SUCCESS) {
        send_err("LS", result);
        return;
    }

    uart_write_string("+LIST ");
    uart_write_u32(num_entries);
    uart_write_crlf();

    for (uint32_t i = 0U; i < num_entries; i++) {
        const char *name = g_entries[i].has_long_name ? g_entries[i].long_filename : g_entries[i].filename;
        uart_write_string(name);
        uart_write_byte(' ');
        uart_write_u32(g_entries[i].file_size);
        uart_write_crlf();
    }
}

/**
 * Handles the STAT command by looking up a file and returning its size
 * 
 * @param name    pointer to the filename to stat
 * 
 */
static void cmd_stat(const char *name) {
    if (!ensure_mounted()) {
        return;
    }
    if (!name || !*name) {
        send_err("STAT", FAT32_INVALID_PARAM);
        return;
    }

    fat32_dir_entry_t entry = {0};
    uint8_t result = fat32_find_file(shell_vbr(), name, &entry);
    if (result != FAT32_SUCCESS) {
        send_err("STAT", result);
        return;
    }

    uart_write_string("+SIZE ");
    uart_write_u32(entry.file_size);
    uart_write_crlf();
}

/**
 * Waits for an ACK line from the host during chunked file transfer protocol
 * 
 */
static bool wait_for_ack(void) {
    char ack_line[SHELL_LINE_MAX];
    uart_read_line(ack_line, SHELL_LINE_MAX);
    if (strcmp(ack_line, "ACK") == 0) {
        return true;
    }
    if (strncmp(ack_line, "ACK ", 4) == 0) {
        return true;
    }
    return false;
}

/**
 * Helper function that null terminates a command line into up to three tokens:
 * command, first argument, and second argument
 * 
 * @param line     mutable input line to tokenize in place
 * 
 * @param cmd      pointer receiving the command token
 * 
 * @param arg1     pointer receiving the first argument token
 * 
 * @param arg2     pointer receiving the second argument token
 * 
 */
static void split_tokens(char *line, char **cmd, char **arg1, char **arg2) {
    *cmd = 0;
    *arg1 = 0;
    *arg2 = 0;
    if (!line) {
        return;
    }

    while (*line == ' ') {
        line++;
    }
    if (*line == '\0') {
        return;
    }
    *cmd = line;
    while (*line != '\0' && *line != ' ') {
        line++;
    }
    if (*line == '\0') {
        return;
    }
    *line++ = '\0';

    while (*line == ' ') {
        line++;
    }
    if (*line == '\0') {
        return;
    }
    *arg1 = line;
    while (*line != '\0' && *line != ' ') {
        line++;
    }
    if (*line == '\0') {
        return;
    }
    *line++ = '\0';

    while (*line == ' ') {
        line++;
    }
    if (*line == '\0') {
        return;
    }
    *arg2 = line;
    while (*line != '\0' && *line != ' ') {
        line++;
    }
    if (*line != '\0') {
        *line = '\0';
    }
}

/**
 * Handles the GET command by streaming a file to the host in SHELL_CHUNK_BYTES
 * chunks with ACK handshaking between each chunk
 * 
 * @param name    pointer to the filename to download
 * 
 */
static void cmd_get(const char *name) {
    if (!ensure_mounted()) {
        return;
    }
    if (!name || !*name) {
        send_err("GET", FAT32_INVALID_PARAM);
        return;
    }

    fat32_dir_entry_t entry = {0};
    uint8_t result = xfer_get_begin(shell_vbr(), name, &entry);
    if (result != FAT32_SUCCESS) {
        send_err("GET", result);
        return;
    }

    uart_write_string("+SIZE ");
    uart_write_u32(entry.file_size);
    uart_write_crlf();

    uint32_t offset = 0U;
    while (offset < entry.file_size) {
        uint32_t chunk = entry.file_size - offset;
        if (chunk > SHELL_CHUNK_BYTES) {
            chunk = SHELL_CHUNK_BYTES;
        }

        uint32_t bytes_read = 0U;
        result = xfer_get_chunk(shell_vbr(), &entry, offset, g_chunk_buf, chunk, &bytes_read);
        if (result != FAT32_SUCCESS) {
            send_err("GET", result);
            return;
        }

        uart_write_string("+READY ");
        uart_write_u32(bytes_read);
        uart_write_crlf();
        for (uint32_t i = 0U; i < bytes_read; i++) {
            uart_write_byte(g_chunk_buf[i]);
        }

        if (!wait_for_ack()) {
            send_err("GETPROTO", 1U);
            return;
        }
        offset += bytes_read;
    }
    send_ok("GET");
}

/**
 * Handles the PUT command by receiving a file from the host in chunks and
 * writing it to the SD card through the xfer layer
 * 
 * @param name        pointer to the destination filename
 * 
 * @param size_text   pointer to the decimal total file size string
 * 
 */
static void cmd_put(const char *name, const char *size_text) {
    if (!ensure_mounted()) {
        return;
    }
    if (!name || !*name || !size_text || !*size_text) {
        send_err("PUT", FAT32_INVALID_PARAM);
        return;
    }

    uint32_t total_size = 0U;
    if (!parse_u32(size_text, &total_size)) {
        send_err("PUT", FAT32_INVALID_PARAM);
        return;
    }

    info_vbr_t *vbr = shell_vbr();
    uint8_t result = xfer_put_begin(vbr, name, total_size);
    if (result != FAT32_SUCCESS) {
        send_err("PUT", result);
        return;
    }

    uart_write_string("+READY ");
    uart_write_u32(SHELL_CHUNK_BYTES);
    uart_write_crlf();

    uint32_t remaining = total_size;
    while (remaining > 0U) {
        uint32_t chunk = remaining > SHELL_CHUNK_BYTES ? SHELL_CHUNK_BYTES : remaining;
        for (uint32_t i = 0U; i < chunk; i++) {
            g_chunk_buf[i] = uart_read_byte();
        }

        uint32_t bytes_written = 0U;
        result = xfer_put_chunk(vbr, g_chunk_buf, chunk, &bytes_written);
        if (result != FAT32_SUCCESS || bytes_written != chunk) {
            xfer_abort(vbr);
            send_err("WRITE", result);
            return;
        }

        remaining -= bytes_written;
        uart_write_string("+ACK ");
        uart_write_u32(bytes_written);
        uart_write_crlf();
    }

    result = xfer_put_end(vbr);
    if (result != FAT32_SUCCESS) {
        xfer_abort(vbr);
        send_err("PUT", result);
        return;
    }
    send_ok("PUT");
}

/**
 * Handles the DEL command by deleting a file from the root directory
 * 
 * @param name    pointer to the filename to delete
 * 
 */
static void cmd_del (const char * name){

    if (!ensure_mounted()) {
        return;
    }

    if (!name || !*name) {
        send_err("DEL", FAT32_INVALID_PARAM);
        return;
    }

    info_vbr_t *vbr = shell_vbr();


    uint8_t result = fat32_delete_file(vbr, name);

    if(result != FAT32_SUCCESS)
    {
        send_err("DEL", result);
        return;
    }

    send_ok("DEL");

}

/**
 * Handles the PLAY command by starting WAV playback through the audio layer
 * 
 * @param name    pointer to the WAV filename to play
 * 
 */
static void cmd_play (const char *name){

    if (!ensure_mounted()) {
        return;
    }

    if (!name || !*name) {
        send_err("PLAY", FAT32_INVALID_PARAM);
        return;
    }

    uint8_t result = audio_play(name);
    if (result != AUDIO_OK)
    {
        send_err("PLAY", (uint32_t)result);
        return;
    }

    send_ok("PLAY");
}

/**
 * Sends the boot banner over UART when the serial shell starts
 * 
 */
void serial_shell_init(void) {
    uart_write_string("+BOOT ipod-fw");
    uart_write_crlf();
}

/**
 * Parses and dispatches a completed command line to the appropriate shell handler
 * 
 */
static void serial_shell_handle_line(void) {
    if (g_line_buf[0] == '\0') {
        return;
    }

    char *cmd = 0;
    char *arg1 = 0;
    char *arg2 = 0;
    split_tokens(g_line_buf, &cmd, &arg1, &arg2);
    if (!cmd) {
        return;
    }

    if (strcmp(cmd, "PING") == 0) {
        uart_write_string("+PONG");
        uart_write_crlf();
    } else if (strcmp(cmd, "MOUNT") == 0) {
        uint8_t result = fs_mount();
        if (result == FS_OK) {
            send_ok("MOUNTED");
        } else {
            send_err("MOUNT", result);
        }
    } else if (strcmp(cmd, "UMOUNT") == 0) {
        if (fs_is_mounted() && xfer_is_active()) {
            xfer_abort(shell_vbr());
        }
        fs_unmount();
        send_ok("UMOUNT");
    } else if (strcmp(cmd, "LS") == 0) {
        cmd_ls();
    } else if (strcmp(cmd, "STAT") == 0) {
        cmd_stat(arg1);
    } else if (strcmp(cmd, "GET") == 0) {
        cmd_get(arg1);
    } else if (strcmp(cmd, "PUT") == 0) {
        cmd_put(arg1, arg2);
    } else if (strcmp(cmd, "ABORT") == 0) {
        if (fs_is_mounted() && xfer_is_active()) {
            xfer_abort(shell_vbr());
        }
        send_ok("ABORT");
    } else if (strcmp(cmd, "DEL") == 0) {
        cmd_del(arg1);
    } else if (strcmp(cmd, "PLAY") == 0) {
        cmd_play(arg1);
    } 
    else {
        send_err("CMD", 1U);
    }
}

/**
 * Polls UART RX, accumulates characters into a line buffer, and dispatches
 * complete lines on newline
 * 
 */
void serial_shell_poll(void) {
    while (uart_rx_available()) {
        char c = (char)uart_read_byte();

        if (c == '\n') {
            g_line_buf[g_line_len] = '\0';
            g_line_len = 0U;
            serial_shell_handle_line();
            continue;
        }

        if (c == '\r') {
            continue;
        }

        if (g_line_len + 1U < SHELL_LINE_MAX) {
            g_line_buf[g_line_len++] = c;
        }
    }
}
