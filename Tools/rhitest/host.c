/*
 * rhitest: runs the core for some frames on one graphics API and writes its
 * pictures, one PPM after another, for compare.py.
 *
 *    rhitest <core> <api> <frames> <output.ppm> [option=value]...
 *
 * from the directory make_rom.py filled. The options are the core's without
 * "supermodel_". The run fails when the core does, or when the API complains.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "host.h"

#define CORE_FUNCTIONS(X) \
   X(retro_set_environment, void, (retro_environment_t)) \
   X(retro_set_video_refresh, void, (retro_video_refresh_t)) \
   X(retro_set_audio_sample, void, (retro_audio_sample_t)) \
   X(retro_set_audio_sample_batch, void, (retro_audio_sample_batch_t)) \
   X(retro_set_input_poll, void, (retro_input_poll_t)) \
   X(retro_set_input_state, void, (retro_input_state_t)) \
   X(retro_init, void, (void)) \
   X(retro_deinit, void, (void)) \
   X(retro_get_system_av_info, void, (struct retro_system_av_info *)) \
   X(retro_load_game, bool, (const struct retro_game_info *)) \
   X(retro_unload_game, void, (void)) \
   X(retro_run, void, (void)) \
   X(retro_serialize_size, size_t, (void)) \
   X(retro_serialize, bool, (void *, size_t)) \
   X(retro_unserialize, bool, (const void *, size_t))

static struct
{
#define X(name, ret, args) ret (*name) args;
   CORE_FUNCTIONS(X)
#undef X
} core;

static const host_api_t *const apis[] =
{
#ifndef HOST_ONLY_METAL
   &host_gl,
   &host_gl_compat,
   &host_vulkan,
#endif
#ifdef HOST_METAL
   &host_metal,
#endif
#ifdef HOST_DEKO3D
   &host_deko3d,
#endif
#ifdef _WIN32
   &host_d3d9,
   &host_d3d11,
   &host_d3d12,
#endif
   NULL
};

static const host_api_t *api;
static struct retro_hw_render_callback hw;
static bool hw_set;
static char **options;
static int option_count;
static FILE *output;
static unsigned pictures, complaints, errors;

void host_complain(const char *text)
{
   complaints++;
   fprintf(stderr, "%s: %s\n", api->name, text);
}

void *host_library(const char *name)
{
#ifdef _WIN32
   return (void *)LoadLibraryA(name);
#else
   return dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
}

void *host_symbol(void *library, const char *name)
{
#ifdef _WIN32
   union { FARPROC f; void *p; } u;
   u.f = GetProcAddress((HMODULE)library, name);
   return u.p;
#else
   return dlsym(library, name);
#endif
}

void host_picture(const void *pixels, unsigned width, unsigned height, ptrdiff_t pitch, bool bgra)
{
   const unsigned char *row = (const unsigned char *)pixels;
   unsigned char *line      = (unsigned char *)malloc((size_t)width * 3);
   unsigned x, y;

   pictures++;
   if (!output || !line)
   {
      free(line);
      return;
   }
   fprintf(output, "P6\n%u %u\n255\n", width, height);
   for (y = 0; y < height; y++, row += pitch)
   {
      for (x = 0; x < width; x++)
      {
         line[x * 3]     = row[x * 4 + (bgra ? 2 : 0)];
         line[x * 3 + 1] = row[x * 4 + 1];
         line[x * 3 + 2] = row[x * 4 + (bgra ? 0 : 2)];
      }
      fwrite(line, 3, width, output);
   }
   free(line);
}

static void core_log(enum retro_log_level level, const char *fmt, ...)
{
   va_list args;
   if (level >= RETRO_LOG_ERROR)
      errors++;
   if (level < RETRO_LOG_WARN && !getenv("RHITEST_VERBOSE"))
      return;
   va_start(args, fmt);
   vfprintf(stderr, fmt, args);
   va_end(args);
}

/* The core reads Games.xml and the ROM set through the frontend's files */

struct retro_vfs_file_handle
{
   FILE *file;
   char path[1024];
};

static const char *RETRO_CALLCONV vfs_get_path(struct retro_vfs_file_handle *h)
{
   return h->path;
}

static struct retro_vfs_file_handle *RETRO_CALLCONV vfs_open(const char *path, unsigned mode, unsigned hints)
{
   struct retro_vfs_file_handle *h;
   (void)hints;
   h = (struct retro_vfs_file_handle *)calloc(1, sizeof(*h));
   if (!h)
      return NULL;
   h->file = fopen(path, (mode & RETRO_VFS_FILE_ACCESS_WRITE)
         ? ((mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? "r+b" : "w+b") : "rb");
   if (!h->file)
   {
      free(h);
      return NULL;
   }
   strncpy(h->path, path, sizeof(h->path) - 1);
   return h;
}

static int RETRO_CALLCONV vfs_close(struct retro_vfs_file_handle *h)
{
   int ret = fclose(h->file);
   free(h);
   return ret;
}

static int64_t RETRO_CALLCONV vfs_tell(struct retro_vfs_file_handle *h)
{
   return ftell(h->file);
}

static int64_t RETRO_CALLCONV vfs_seek(struct retro_vfs_file_handle *h, int64_t offset, int whence)
{
   if (fseek(h->file, (long)offset, whence == RETRO_VFS_SEEK_POSITION_START ? SEEK_SET
            : whence == RETRO_VFS_SEEK_POSITION_CURRENT ? SEEK_CUR : SEEK_END))
      return -1;
   return 0;                  /* as RetroArch's does */
}

static int64_t RETRO_CALLCONV vfs_size(struct retro_vfs_file_handle *h)
{
   long at = ftell(h->file), size;
   fseek(h->file, 0, SEEK_END);
   size = ftell(h->file);
   fseek(h->file, at, SEEK_SET);
   return size;
}

static int64_t RETRO_CALLCONV vfs_read(struct retro_vfs_file_handle *h, void *data, uint64_t size)
{
   return (int64_t)fread(data, 1, (size_t)size, h->file);
}

static int64_t RETRO_CALLCONV vfs_write(struct retro_vfs_file_handle *h, const void *data, uint64_t size)
{
   return (int64_t)fwrite(data, 1, (size_t)size, h->file);
}

static int RETRO_CALLCONV vfs_flush(struct retro_vfs_file_handle *h)
{
   return fflush(h->file);
}

static int RETRO_CALLCONV vfs_mkdir(const char *path)
{
   (void)path;                /* make_rom.py made them */
   return -2;
}

static int RETRO_CALLCONV vfs_stat(const char *path, int32_t *size)
{
   struct stat st;
   if (stat(path, &st))
      return 0;
   if (size)
      *size = (int32_t)st.st_size;
   return RETRO_VFS_STAT_IS_VALID | (S_ISDIR(st.st_mode) ? RETRO_VFS_STAT_IS_DIRECTORY : 0);
}

static struct retro_vfs_interface vfs;

static bool environment(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback *)data)->log = core_log;
         return true;
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char **)data = "system";
         return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         return true;
      case RETRO_ENVIRONMENT_GET_VFS_INTERFACE:
         vfs.get_path = vfs_get_path;
         vfs.open     = vfs_open;
         vfs.close    = vfs_close;
         vfs.size     = vfs_size;
         vfs.tell     = vfs_tell;
         vfs.seek     = vfs_seek;
         vfs.read     = vfs_read;
         vfs.write    = vfs_write;
         vfs.flush    = vfs_flush;
         vfs.stat     = vfs_stat;
         vfs.mkdir    = vfs_mkdir;
         ((struct retro_vfs_interface_info *)data)->iface = &vfs;
         return true;
      case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
         *(unsigned *)data = api->preferred;
         return false;          /* no switching of drivers */
      case RETRO_ENVIRONMENT_SET_HW_RENDER:
         if (!api->request((struct retro_hw_render_callback *)data))
            return false;
         hw     = *(struct retro_hw_render_callback *)data;
         hw_set = true;
         return true;
      case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
         return api->negotiate && api->negotiate(data);
      case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT:
         if (!api->negotiation_version)
            return false;
         ((struct retro_hw_render_context_negotiation_interface *)data)->interface_version = api->negotiation_version();
         return true;
      case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
         if (!api->render_interface)
            return false;
         *(const void **)data = api->render_interface();
         return *(const void **)data != NULL;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
      {
         struct retro_variable *var = (struct retro_variable *)data;
         static const char prefix[] = "supermodel_";
         size_t length;
         int i;
         var->value = NULL;
         if (strncmp(var->key, prefix, sizeof(prefix) - 1))
            return false;
         length = strlen(var->key + sizeof(prefix) - 1);
         for (i = 0; i < option_count; i++)
         {
            if (!strncmp(options[i], var->key + sizeof(prefix) - 1, length) && options[i][length] == '=')
            {
               var->value = options[i] + length + 1;
               return true;
            }
         }
         return false;
      }
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *(bool *)data = false;
         return true;
      default:
         break;
   }
   return false;
}

static void video_refresh(const void *data, unsigned width, unsigned height, size_t pitch)
{
   (void)pitch;
   if (data == RETRO_HW_FRAME_BUFFER_VALID)
      api->frame_end(width, height);
}

static void audio_sample(int16_t left, int16_t right)
{
   (void)left;
   (void)right;
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   (void)data;
   return frames;
}

static void input_poll(void)
{
}

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
   (void)port;
   (void)device;
   (void)index;
   (void)id;
   return 0;
}

int main(int argc, char **argv)
{
   struct retro_game_info game;
   struct retro_system_av_info av;
   void *library;
   int frames, i, resets;

   if (argc < 5)
   {
      fprintf(stderr, "usage: rhitest core api frames output.ppm [option=value]...\n");
      return 2;
   }
   for (i = 0; apis[i] && strcmp(apis[i]->name, argv[2]); i++)
      ;
   api = apis[i];
   if (!api)
   {
      fprintf(stderr, "no such api: %s\n", argv[2]);
      return 2;
   }
   frames       = atoi(argv[3]);
   options      = argv + 5;
   option_count = argc - 5;
   library      = host_library(argv[1]);
   if (!library)
   {
      fprintf(stderr, "cannot load %s\n", argv[1]);
      return 2;
   }
#define X(name, ret, args) \
   { \
      union { void *p; ret (*f) args; } u; \
      u.p = host_symbol(library, #name); \
      core.name = u.f; \
      if (!u.p) \
         return 2; \
   }
   CORE_FUNCTIONS(X)
#undef X
   if (strcmp(argv[4], "-"))
      output = fopen(argv[4], "wb");

   core.retro_set_environment(environment);
   core.retro_set_video_refresh(video_refresh);
   core.retro_set_audio_sample(audio_sample);
   core.retro_set_audio_sample_batch(audio_batch);
   core.retro_set_input_poll(input_poll);
   core.retro_set_input_state(input_state);
   core.retro_init();
   memset(&game, 0, sizeof(game));
   game.path = "synth.zip";
   if (!core.retro_load_game(&game) || !hw_set)
   {
      fprintf(stderr, "the core did not load\n");
      return 1;
   }
   core.retro_get_system_av_info(&av);
   /* RHITEST_RESETS: take the context away and give it back this many times */
   resets = getenv("RHITEST_RESETS") ? atoi(getenv("RHITEST_RESETS")) : 0;
   if (!api->open(av.geometry.max_width, av.geometry.max_height))
   {
      fprintf(stderr, "no %s device\n", api->name);
      return 3;
   }
   hw.context_reset();
   for (i = 0; i < frames; i++)
   {
      if (resets && i && i % (frames / (resets + 1)) == 0)
      {
         hw.context_destroy();
         hw.context_reset();
         resets--;
      }
      api->frame_begin();
      core.retro_run();
   }
   /* the order RetroArch has */
   if (hw.context_destroy)
      hw.context_destroy();
   core.retro_unload_game();
   core.retro_deinit();
   api->close();
   if (output)
      fclose(output);
   printf("%s: %u pictures, %u complaints, %u errors\n", api->name, pictures, complaints, errors);
   return (complaints || errors) ? 1 : 0;
}
