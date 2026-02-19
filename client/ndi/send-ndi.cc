// -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; -*-
// Copyright (C) 2016 Henner Zeller <h.zeller@acm.org>
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation version 2.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://gnu.org/licenses/gpl-2.0.txt>

#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "ndi_receiver.h"
#include "udp-flaschen-taschen.h"
#include "frame_convert.h"
#include <atomic>

#define BYTES_PER_PIXEL 3

static UDPFlaschenTaschen *display = NULL;
static uint8_t* output_bgr = NULL;
static int output_bgr_size = 0;
static std::atomic<bool> processing_frame(false);
static int frame_count = 0;
static struct timespec fps_start;
static pthread_mutex_t frame_mutex = PTHREAD_MUTEX_INITIALIZER;

volatile bool interrupt_received = false;
static void InterruptHandler(int)
{
    interrupt_received = true;
}

// Discovery callback for --list mode
static ndi_source_info_t found_sources[NDI_MAX_SOURCES];
static int found_count = 0;
static volatile bool sources_updated = false;

static void discovery_callback(const ndi_source_info_t* sources, int count, void* userdata)
{
    (void)userdata;
    pthread_mutex_lock(&frame_mutex);
    found_count = count < NDI_MAX_SOURCES ? count : NDI_MAX_SOURCES;
    memcpy(found_sources, sources, found_count * sizeof(ndi_source_info_t));
    sources_updated = true;
    pthread_mutex_unlock(&frame_mutex);
}

static void frame_callback(const uint8_t* data, int width, int height, int stride, void* userdata)
{
    (void)userdata;

    // Try to grab processing lock (non-blocking).
    bool expected = false;
    if (!processing_frame.compare_exchange_strong(expected, true))
        return;

    int out_w = display->width();
    int out_h = display->height();

    // Ensure output buffer (reuse if possible).
    int needed = out_w * out_h * BYTES_PER_PIXEL;
    if (output_bgr_size < needed) {
        uint8_t *tmp = (uint8_t*)realloc(output_bgr, needed);
        if (!tmp) {
            processing_frame.store(false);
            output_bgr_size = 0;
            return;
        }
        output_bgr = tmp;
        output_bgr_size = needed;
    }

    // Convert BGRX→BGR (with optional scaling)
    if (width == out_w && height == out_h) {
        frame_convert_direct(data, width, height, stride, output_bgr, 1.0);
    } else {
        // Log resolution mismatch once
        static int mismatch_logged = 0;
        if (!mismatch_logged) {
            fprintf(stderr, "NDI resolution %dx%d != LED %dx%d, scaling enabled\n",
                    width, height, out_w, out_h);
            mismatch_logged = 1;
        }
        frame_convert_scale(data, width, height, stride, output_bgr, out_w, out_h, 1.0);
    }

    // Send to display
    uint8_t *p = output_bgr;
    for (int y = 0; y < out_h; ++y) {
        for (int x = 0; x < out_w; ++x) {
            Color c = { p[2], p[1], p[0] };
            display->SetPixel(x, y, c);
            p += BYTES_PER_PIXEL;
        }
    }
    display->Send();

    // FPS counter
    frame_count++;
    if (frame_count % 150 == 0) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = (now.tv_sec - fps_start.tv_sec) + (now.tv_nsec - fps_start.tv_nsec) / 1e9;
        if (elapsed > 0) {
            fprintf(stderr, "%.1f fps (%d frames in %.1fs)\n", frame_count / elapsed, frame_count, elapsed);
        }
    }

    processing_frame.store(false);
}

static int usage(const char* progname)
{
    fprintf(stderr, "usage: %s [Options]\n", progname);
    fprintf(stderr, "Options:\n"
                    "\t-g <width>x<height>[+<off_x>+<off_y>[+<layer>]] : Output geometry. Default 45x35+0+0+0\n"
                    "\t-h  --host <host>      Flaschen-Taschen display hostname.\n"
                    "\t-s, --source NAME      NDI source name (substring match)\n"
                    "\t-l, --list             List available NDI sources and exit\n");
    return 1;
}

int main(int argc, char* argv[])
{
    const char* source_name = NULL;
    const char* host = NULL;
    bool list_mode = false;
    int width = 45;
    int height = 35;
    int off_x = 0;
    int off_y = 0;
    int off_z = 0;

    static struct option long_options[] = {
        { "host", required_argument, 0, 'h' },
        { "source", required_argument, 0, 's' },
        { "list", no_argument, 0, 'l' },
        { "help", no_argument, 0, 'p' },
        { 0, 0, 0, 0 }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "g:s:h:lp", long_options, NULL)) != -1) {
        switch (opt) {
        case 'g':
            if (sscanf(optarg, "%dx%d%d%d%d", &width, &height, &off_x, &off_y, &off_z)
                < 2) {
                fprintf(stderr, "Invalid size spec '%s'", optarg);
                return usage(argv[0]);
            }
            break;
        case 'h':
            host = optarg;
            break;
        case 's':
            source_name = optarg;
            break;
        case 'l':
            list_mode = true;
            break;
        case 'p':
        default:
            usage(argv[0]);
            return opt == 'h' ? 0 : 1;
        }
    }

    // Initialize NDI
    if (ndi_init() != 0) {
        fprintf(stderr, "Failed to initialize NDI\n");
        return 1;
    }

    // List mode: discover sources and print them
    if (list_mode) {
        fprintf(stderr, "Searching for NDI sources (5 seconds)...\n");
        ndi_start_discovery(discovery_callback, NULL);
        for (int i = 0; i < 5 && !interrupt_received; i++) {
            sleep(1);
        }
        ndi_stop_discovery();

        pthread_mutex_lock(&frame_mutex);
        if (found_count == 0) {
            printf("No NDI sources found.\n");
        } else {
            printf("Found %d NDI source(s):\n", found_count);
            for (int i = 0; i < found_count; i++) {
                printf("  [%d] %s\n", i + 1, found_sources[i].name);
            }
        }
        pthread_mutex_unlock(&frame_mutex);

        ndi_shutdown();
        return 0;
    }

    // Validate required arguments
    if (!source_name) {
        fprintf(stderr, "Error: --source is required (use --list to find sources)\n");
        ndi_shutdown();
        return 1;
    }

    if (width < 1 || height < 1) {
        fprintf(stderr, "%dx%d is a rather unusual size\n", width, height);
        return usage(argv[0]);
    }

    int fd = OpenFlaschenTaschenSocket(host);
    if (fd < 0) {
        fprintf(stderr, "Cannot connect.\n");
        return 1;
    }

    display = new UDPFlaschenTaschen (fd, width, height);
    display->SetOffset(off_x, off_y, off_z);

    // Setup signal handlers
    signal(SIGINT, InterruptHandler);
    signal(SIGTERM, InterruptHandler);

    // Start discovery to find the source
    fprintf(stderr, "Discovering NDI sources...\n");
    ndi_start_discovery(discovery_callback, NULL);

    // Wait for the requested source to appear
    const char* matched_name = NULL;
    const char* matched_url = NULL;
    int wait_count = 0;

    while (!interrupt_received && !matched_name) {
        sleep(1);
        wait_count++;

        pthread_mutex_lock(&frame_mutex);
        if (sources_updated) {
            for (int i = 0; i < found_count; i++) {
                if (strstr(found_sources[i].name, source_name) != NULL) {
                    // Substring match found
                    static char name_buf[NDI_SOURCE_NAME_LEN];
                    static char url_buf[NDI_SOURCE_NAME_LEN];
                    memcpy(name_buf, found_sources[i].name, NDI_SOURCE_NAME_LEN - 1);
                    name_buf[NDI_SOURCE_NAME_LEN - 1] = '\0';
                    memcpy(url_buf, found_sources[i].url, NDI_SOURCE_NAME_LEN - 1);
                    url_buf[NDI_SOURCE_NAME_LEN - 1] = '\0';
                    matched_name = name_buf;
                    matched_url = url_buf;
                    break;
                }
            }
            sources_updated = false;
        }
        pthread_mutex_unlock(&frame_mutex);

        if (!matched_name && wait_count % 5 == 0) {
            fprintf(stderr, "Still searching for NDI source matching \"%s\"... (%d sources found so far)\n",
                source_name, found_count);
        }
    }

    if (interrupt_received) {
        fprintf(stderr, "Interrupted while searching for source\n");
        goto cleanup;
    }

    fprintf(stderr, "Found NDI source: %s\n", matched_name);

    // Connect to NDI source
    ndi_set_frame_callback(frame_callback, NULL);
    if (ndi_connect(matched_name, matched_url) != 0) {
        fprintf(stderr, "Failed to connect to NDI source\n");
        goto cleanup;
    }

    // Start FPS counter
    clock_gettime(CLOCK_MONOTONIC, &fps_start);

    fprintf(stderr, "Running. Press Ctrl+C to stop.\n");

    // Main loop — just wait for signal
    while (!interrupt_received) {
        sleep(1);
    }

    fprintf(stderr, "\nShutting down...\n");

cleanup:
    ndi_disconnect();
    ndi_stop_discovery();
    ndi_shutdown();
    free(output_bgr);

    // Don't let leftovers cover up content.
    display->Clear();
    display->Send();

    close(fd);

    fprintf(stderr, "Done. %d frames sent.\n", frame_count);
    return 0;
}