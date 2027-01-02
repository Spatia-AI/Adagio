/*
 * Copyright (c) 2024-2026 Spatia-AI
 * https://github.com/Spatia-AI/Adagio
 *
 * Library...: Adagio
 * File......: file.c
 *
 * Files are opened by paths in UTF-8 and saved in one step.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* for nanosleep */
#endif

#include "adagio.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32

#include <windows.h>

static wchar_t *toWide( const char *text )
{
   int length    = MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0 );
   wchar_t *wide = length > 0 ? malloc( ( size_t )length * sizeof( wchar_t ) ) : NULL;

   if( wide != NULL )
      MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, length );
   return wide;
}

FILE *adg_file_open( const char *path, const char *mode )
{
   wchar_t *widePath = toWide( path );
   wchar_t *wideMode = toWide( mode );
   FILE *file        = NULL;

   if( widePath != NULL && wideMode != NULL )
      file = _wfopen( widePath, wideMode );
   else
      errno = EINVAL;
   free( widePath );
   free( wideMode );
   return file;
}

static int replaceFile( const char *from, const char *to )
{
   wchar_t *wideFrom = toWide( from );
   wchar_t *wideTo   = toWide( to );
   int done          = 0;

   /* The change is retried for about a second when the file is held by another program. */
   for( DWORD delay = 1; wideFrom != NULL && wideTo != NULL && delay <= 512; delay *= 2 )
   {
      DWORD error;

      done  = MoveFileExW( wideFrom, wideTo, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ) != 0;
      error = done ? ERROR_SUCCESS : GetLastError();
      if( error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION )
         break;
      Sleep( delay );
   }

   free( wideFrom );
   free( wideTo );
   return done;
}

static void removeFile( const char *path )
{
   wchar_t *widePath = toWide( path );

   if( widePath != NULL )
      DeleteFileW( widePath );
   free( widePath );
}

static void pauseFor( unsigned milliseconds )
{
   Sleep( milliseconds );
}

#else

FILE *adg_file_open( const char *path, const char *mode )
{
   return fopen( path, mode );
}

static int replaceFile( const char *from, const char *to )
{
   return rename( from, to ) == 0;
}

static void removeFile( const char *path )
{
   remove( path );
}

static void pauseFor( unsigned milliseconds )
{
   const struct timespec span = { 0, ( long )milliseconds * 1000000L };

   nanosleep( &span, NULL );
}

#endif

FILE *adg_temp_open( const char *path, char **temporary )
{
   size_t length = strlen( path );
   FILE *file;

   *temporary = malloc( length + sizeof( ".new" ) );
   if( *temporary == NULL )
      return NULL;
   memcpy( *temporary, path, length );
   memcpy( *temporary + length, ".new", sizeof( ".new" ) );

   /*
    * The file is made only when it does not exist, so two programs never write to it at the same
    * time. When it is still there after about a second, it was left by an interrupted save.
    */
   file = adg_file_open( *temporary, "wbx" );
   for( unsigned delay = 1; file == NULL && ( errno == EEXIST || errno == EACCES ) && delay <= 512; delay *= 2 )
   {
      pauseFor( delay );
      file = adg_file_open( *temporary, "wbx" );
   }
   if( file == NULL && errno == EEXIST )
   {
      removeFile( *temporary );
      file = adg_file_open( *temporary, "wbx" );
   }
   if( file == NULL )
   {
      free( *temporary );
      *temporary = NULL;
   }
   return file;
}

int adg_temp_close( FILE *file, const char *path, char *temporary )
{
   int done = !ferror( file );

   done = fclose( file ) == 0 && done;
   done = done && path != NULL && replaceFile( temporary, path );
   if( !done )
      removeFile( temporary );
   free( temporary );
   return done;
}
