#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaCodec.h>

/* Decode an MP4 through Android's own stack and report what came out.
   No assertions on size: the point is to prove the file is readable and that
   every frame arrives, not to test a particular geometry. */
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: check FILE.mp4\n"); return 2; }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { perror(argv[1]); return 2; }

    AMediaExtractor *ex = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(ex, fd, 0, lseek(fd, 0, SEEK_END))) {
        fprintf(stderr, "extractor rejected the file\n"); return 3;
    }
    close(fd);
    fprintf(stderr, "tracks: %d\n", (int)AMediaExtractor_getTrackCount(ex));
    if (AMediaExtractor_getTrackCount(ex) != 1) return 3;

    AMediaFormat *fmt = AMediaExtractor_getTrackFormat(ex, 0);
    int w = 0, h = 0; int64_t dur = 0; const char *mime = "?";
    AMediaFormat_getString(fmt, "mime", &mime);
    AMediaFormat_getInt32(fmt, "width", &w);
    AMediaFormat_getInt32(fmt, "height", &h);
    AMediaFormat_getInt64(fmt, "durationUs", &dur);
    fprintf(stderr, "%s %dx%d duration %.3f s\n", mime, w, h, dur / 1e6);
    if (AMediaExtractor_selectTrack(ex, 0)) return 3;

    AMediaCodec *codec = AMediaCodec_createDecoderByType(mime);
    if (!codec) return 4;
    if (AMediaCodec_configure(codec, fmt, NULL, NULL, 0)) return 4;
    if (AMediaCodec_start(codec)) return 4;

    int in = 0, out = 0, eos = 0, done = 0, idle = 0;
    while (!done && idle < 2000) {
        if (!eos) {
            ssize_t i = AMediaCodec_dequeueInputBuffer(codec, 5000);
            if (i >= 0) {
                size_t sz; uint8_t *buf = AMediaCodec_getInputBuffer(codec, i, &sz);
                ssize_t got = AMediaExtractor_readSampleData(ex, buf, sz);
                int64_t pts = AMediaExtractor_getSampleTime(ex);
                if (got < 0) { eos = 1; got = 0; pts = 0; }
                else { in++; AMediaExtractor_advance(ex); }
                AMediaCodec_queueInputBuffer(codec, i, 0, (size_t)got, pts,
                    eos ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0);
                idle = 0;
            }
        }
        AMediaCodecBufferInfo info;
        ssize_t o = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000);
        if (o >= 0) {
            idle = 0;
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) done = 1;
            else if (info.size) {
                static const int grab[] = {0, 240, 300, 560, 620, 780, 900, 1120};
                for (int g = 0; g < 8; g++)
                    if (out == grab[g] && info.size >= w*h*3/2) {
                        size_t sz; uint8_t *p = AMediaCodec_getOutputBuffer(codec, o, &sz);
                        char name[64];
                        snprintf(name, sizeof name, "vid-%04d.ppm", out);
                        FILE *f = fopen(name, "wb");
                        fprintf(f, "P6\n%d %d\n255\n", w, h);
                        for (int y = 0; y < h; y++)
                            for (int x = 0; x < w; x++) {
                                int Y = p[y*w+x];
                                int U = p[w*h + (y/2)*(w/2) + (x/2)] - 128;
                                int V = p[w*h + (w/2)*(h/2) + (y/2)*(w/2) + (x/2)] - 128;
                                int C = Y - 16, D = U, E = V;
                                int r = (298*C + 409*E + 128) >> 8;
                                int gg = (298*C - 100*D - 208*E + 128) >> 8;
                                int bb = (298*C + 516*D + 128) >> 8;
                                fputc(bb < 0 ? 0 : bb > 255 ? 255 : bb, f);
                                fputc(gg < 0 ? 0 : gg > 255 ? 255 : gg, f);
                                fputc(r < 0 ? 0 : r > 255 ? 255 : r, f);
                            }
                        fclose(f);
                    }
                out++;
            }
            AMediaCodec_releaseOutputBuffer(codec, o, 0);
        } else idle++;
    }
    fprintf(stderr, "samples in %d, frames decoded %d, eos %d\n", in, out, done);

    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
    AMediaFormat_delete(fmt);
    AMediaExtractor_delete(ex);
    return !(done && out > 0 && out == in);
}
