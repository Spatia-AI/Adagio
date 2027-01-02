/*
 * Copyright (c) 2024-2026 Spatia-AI
 * https://github.com/Spatia-AI/Adagio
 *
 * Library...: Adagio
 * File......: memory.c
 *
 * The memory is kept as plain text, one experience per line, with fields separated by tabs:
 *
 *    adagio  2  <next id>
 *    <id>  <when>  <kind>  <positive>  <source>  <subject>  <relation>  <object>  <details>
 *
 * The details are fields with names, and only those that are known are written:
 *
 *    from=2027-01-01  until=2027-01-01  with=z Anną  chat=20270102-101500
 *
 * In the format 1 there are no details, and the object is never empty. Such a file is changed
 * to the format 2 only when something has to be saved that does not fit in it. A kind or a name
 * of a detail that is not known here comes from a newer version of the library, so more of them
 * can be added without a new format.
 *
 * The uses in answers are kept in <path>.used, and the questions asked by the program in
 * <path>.asked. They can be lost without harm to the memory:
 *
 *    adagio-used  1
 *    <id>  <time of the last use>  <number of uses>
 *
 *    adagio-asked  1
 *    <id>  <time of the last question>  <number of questions left without an answer>
 */

#include "adagio.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FIELD_COUNT  8
#define DETAIL_COUNT 4
#define USED_HEADER  "adagio-used\t1"
#define ASKED_HEADER "adagio-asked\t1"
#define WEEK         ( 7 * 24 * 60 * 60 )
#define MONTH        ( 30 * 24 * 60 * 60 )
#define NEVER        1000000 /* so many questions without an answer are noted for "do not ask" */
#define LETTERS      64  /* longer words are not compared by their endings */
#define MARKS        " \t\r\n.,;:!?\"()"

/* A word joined with others by ADG_SAME. All words of one group have the same root. */
typedef struct
{
   const char *word;
   const char *root;
} Link;

struct AdgMemory
{
   char          *path;
   char          *oldPath;
   char          *usedPath;
   char          *askedPath;
   AdgExperience *items;
   size_t        count;
   size_t        capacity;
   uint64_t      nextId;
   int           version; /* the format of the file */
   Link          *links; /* sorted by word; the texts belong to the experiences */
   size_t        linkCount;
   uint64_t      sum;       /* of the file as it was last read or saved */
   int           usedLost;  /* 1 when the file of the uses cannot be read; it is not overwritten then */
   int           askedLost; /* the same for the file of the questions */
   AdgNature     ( *natureOf )( const AdgMemory *memory, const AdgExperience *item ); /* NULL when not given */
};

/* ---- text ---- */

static char *copyText( const char *text )
{
   size_t size = strlen( text ) + 1;
   char *copy  = malloc( size );

   if( copy != NULL )
      memcpy( copy, text, size );
   return copy;
}

static char *joinText( const char *first, const char *second )
{
   size_t length = strlen( first );
   size_t size   = strlen( second ) + 1;
   char *joined  = malloc( length + size );

   if( joined != NULL )
   {
      memcpy( joined, first, length );
      memcpy( joined + length, second, size );
   }
   return joined;
}

static int isFilled( const char *text )
{
   return text != NULL && text[ 0 ] != '\0';
}

/* A byte of a small letter for a byte of a capital one. Polish letters have two bytes in UTF-8. */
static unsigned char smallByte( unsigned char before, unsigned char byte )
{
   if( byte >= 'A' && byte <= 'Z' )
      return ( unsigned char )( byte + ( 'a' - 'A' ) );
   if( before == 0xC3 && byte == 0x93 ) /* O with an accent */
      return 0xB3;
   if( before == 0xC4 && ( byte == 0x84 || byte == 0x86 || byte == 0x98 ) ) /* A, C, E */
      return ( unsigned char )( byte + 1 );
   if( before == 0xC5 && ( byte == 0x81 || byte == 0x83 || byte == 0x9A || byte == 0xB9 || byte == 0xBB ) )
      return ( unsigned char )( byte + 1 ); /* L, N, S, Z, Z */
   return byte;
}

/* The number of bytes that both texts have in common at the beginning. */
static size_t commonBytes( const char *first, const char *second )
{
   const unsigned char *a = ( const unsigned char * )first;
   const unsigned char *b = ( const unsigned char * )second;
   size_t i               = 0;

   while( a[ i ] != 0 && b[ i ] != 0 &&
          smallByte( i > 0 ? a[ i - 1 ] : 0, a[ i ] ) == smallByte( i > 0 ? b[ i - 1 ] : 0, b[ i ] ) )
      i++;
   return i;
}

int adg_compare_text( const char *first, const char *second )
{
   const unsigned char *a = ( const unsigned char * )first;
   const unsigned char *b = ( const unsigned char * )second;
   size_t i               = commonBytes( first, second );

   return ( int )smallByte( i > 0 ? a[ i - 1 ] : 0, a[ i ] ) - ( int )smallByte( i > 0 ? b[ i - 1 ] : 0, b[ i ] );
}

static void writeText( FILE *file, const char *text )
{
   for( ; *text != '\0'; ++text )
   {
      switch( *text )
      {
         case '\\':
            fputs( "\\\\", file );
            break;
         case '\t':
            fputs( "\\t", file );
            break;
         case '\n':
            fputs( "\\n", file );
            break;
         case '\r':
            fputs( "\\r", file );
            break;
         default:
            fputc( *text, file );
      }
   }
}

/* Text saved by writeText is restored in place. */
static int unescape( char *text )
{
   char *out = text;

   for( ; *text != '\0'; ++text )
   {
      if( *text != '\\' )
      {
         *out++ = *text;
         continue;
      }
      switch( *++text )
      {
         case '\\':
            *out++ = '\\';
            break;
         case 't':
            *out++ = '\t';
            break;
         case 'n':
            *out++ = '\n';
            break;
         case 'r':
            *out++ = '\r';
            break;
         default:
            return 0;
      }
   }
   *out = '\0';
   return 1;
}

/* ---- days ---- */

/* The number of days from 1970-01-01 to a day of the calendar. The year begins in March here. */
static int64_t dayNumber( int64_t year, int month, int day )
{
   int64_t shifted = month > 2 ? year : year - 1;
   int64_t inYear  = ( 153 * ( month > 2 ? month - 3 : month + 9 ) + 2 ) / 5 + day - 1;

   return 365 * shifted + shifted / 4 - shifted / 100 + shifted / 400 + inYear - 719468;
}

/* -1 is returned when the text does not begin with so many digits. */
static int readDigits( const char *text, int size )
{
   int number = 0;

   for( int i = 0; i < size; ++i )
   {
      if( text[ i ] < '0' || text[ i ] > '9' )
         return -1;
      number = 10 * number + text[ i ] - '0';
   }
   return number;
}

/* The week 1 has January 4 in it, and every week begins on Monday. */
int adg_days( const char *text, int64_t *first, int64_t *last )
{
   size_t length = strlen( text );
   int year      = readDigits( text, 4 );
   int64_t from, until;
   int month, day;

   if( year < 1 || ( length > 4 && text[ 4 ] != '-' ) )
      return 0;
   if( length == 4 )
   {
      from  = dayNumber( year, 1, 1 );
      until = dayNumber( year + 1, 1, 1 ) - 1;
   }
   else if( length == 8 && text[ 5 ] == 'W' )
   {
      int week = readDigits( text + 6, 2 );

      from  = dayNumber( year, 1, 4 );
      from += 7 * ( week - 1 ) - ( from + 719468 + 2 ) % 7;
      until = from + 6;
      if( week < 1 || from + 3 >= dayNumber( year + 1, 1, 1 ) )
         return 0;
   }
   else if( length == 7 || ( length == 10 && text[ 7 ] == '-' ) )
   {
      month = readDigits( text + 5, 2 );
      if( month < 1 || month > 12 )
         return 0;
      from  = dayNumber( year, month, 1 );
      until = dayNumber( year + month / 12, month % 12 + 1, 1 ) - 1;
      if( length == 10 )
      {
         day = readDigits( text + 8, 2 );
         if( day < 1 || from + day - 1 > until )
            return 0;
         from += day - 1;
         until = from;
      }
   }
   else
      return 0;

   *first = from;
   *last  = until;
   return 1;
}

int64_t adg_day_of( int64_t when )
{
   const int64_t length = 24 * 60 * 60;
   time_t seconds       = ( time_t )when;
   struct tm *local     = localtime( &seconds );

   if( local == NULL )
      return when / length - ( when % length < 0 );
   return dayNumber( ( int64_t )local->tm_year + 1900, local->tm_mon + 1, local->tm_mday );
}

void adg_day_text( int64_t day, char text[ ADG_DAY_BYTES ] )
{
   const int64_t first = dayNumber( 1, 1, 1 );
   const int64_t last  = dayNumber( 9999, 12, 31 );
   int month           = 12;
   int64_t year;
   char written[ 64 ];

   day  = day < first ? first : day > last ? last : day;
   year = ( day + 719468 ) * 400 / 146097 + 1;
   while( dayNumber( year, 1, 1 ) > day )
      year--;
   while( dayNumber( year, month, 1 ) > day )
      month--;
   snprintf( written, sizeof( written ), "%04" PRId64 "-%02d-%02d", year, month,
             ( int )( day - dayNumber( year, month, 1 ) ) + 1 );
   memcpy( text, written, ADG_DAY_BYTES - 1 );
   text[ ADG_DAY_BYTES - 1 ] = '\0';
}

/* ---- experiences ---- */

static void freeTexts( AdgExperience *item )
{
   free( item->source );
   free( item->subject );
   free( item->relation );
   free( item->object );
   free( item->from );
   free( item->until );
   free( item->with );
   free( item->chat );
}

static int joinsWords( const AdgExperience *item )
{
   return strcmp( item->relation, ADG_SAME ) == 0;
}

int adg_is_event( const AdgExperience *item )
{
   return isFilled( item->from ) && isFilled( item->until ) && strcmp( item->from, item->until ) == 0;
}

/* The time of an event, by which it is told apart from other events. It is empty for a state. */
static const char *eventOf( const AdgExperience *item )
{
   return adg_is_event( item ) ? item->from : "";
}

static int isDated( const AdgExperience *item )
{
   return item->from[ 0 ] != '\0' || item->until[ 0 ] != '\0';
}

/* It was said before the time it is about. */
static int isPlan( const AdgExperience *item )
{
   return item->from[ 0 ] != '\0' && item->begins > item->said;
}

/*
 * The object can be empty, but two words are needed to join them, and it is not known when. A
 * time has to exist, and it cannot end before it begins.
 */
static int isValid( const AdgExperience *item )
{
   int64_t first = INT64_MIN, last = INT64_MAX, ignored;

   if( !isFilled( item->source ) || !isFilled( item->subject ) || !isFilled( item->relation ) || item->object == NULL )
      return 0;
   if( joinsWords( item ) && ( !isFilled( item->object ) || isFilled( item->from ) || isFilled( item->until ) ) )
      return 0;
   if( isFilled( item->from ) && !adg_days( item->from, &first, &ignored ) )
      return 0;
   if( isFilled( item->until ) && !adg_days( item->until, &ignored, &last ) )
      return 0;
   return first <= last;
}

static char *copyOrEmpty( const char *text )
{
   return copyText( text != NULL ? text : "" );
}

/* The texts are copied, and the days are counted from them. 0 is returned when no memory is left. */
static int copyItem( AdgExperience *item, const AdgExperience *from )
{
   int64_t ignored;

   *item          = *from;
   item->source   = copyText( from->source );
   item->subject  = copyText( from->subject );
   item->relation = copyText( from->relation );
   item->object   = copyText( from->object );
   item->from     = copyOrEmpty( from->from );
   item->until    = copyOrEmpty( from->until );
   item->with     = copyOrEmpty( from->with );
   item->chat     = copyOrEmpty( from->chat );
   if( item->source == NULL || item->subject == NULL || item->relation == NULL || item->object == NULL ||
       item->from == NULL || item->until == NULL || item->with == NULL || item->chat == NULL )
   {
      freeTexts( item );
      return 0;
   }

   item->said   = adg_day_of( item->when );
   item->begins = isFilled( item->until ) ? INT64_MIN : item->said;
   item->ends   = INT64_MAX;
   if( isFilled( item->from ) )
      adg_days( item->from, &item->begins, &ignored );
   if( isFilled( item->until ) )
      adg_days( item->until, &ignored, &item->ends );
   return 1;
}

static int addItem( AdgMemory *memory, const AdgExperience *from )
{
   if( memory->count == memory->capacity )
   {
      size_t capacity      = memory->capacity ? memory->capacity * 2 : 64;
      AdgExperience *items = realloc( memory->items, capacity * sizeof( *items ) );

      if( items == NULL )
         return 0;
      memory->items    = items;
      memory->capacity = capacity;
   }
   if( !copyItem( &memory->items[ memory->count ], from ) )
      return 0;
   memory->count++;
   return 1;
}

/* The experiences are always in the order of their ids. */
static AdgExperience *findId( AdgMemory *memory, uint64_t id )
{
   size_t low = 0, high = memory->count;

   while( low < high )
   {
      size_t middle = low + ( high - low ) / 2;

      if( memory->items[ middle ].id < id )
         low = middle + 1;
      else
         high = middle;
   }
   return low < memory->count && memory->items[ low ].id == id ? &memory->items[ low ] : NULL;
}

static int compareLinks( const void *a, const void *b )
{
   return adg_compare_text( ( ( const Link * )a )->word, ( ( const Link * )b )->word );
}

/* The word that stands for the whole group of the given one, or the word itself. */
static const char *rootOf( const AdgMemory *memory, const char *word )
{
   const Link asked = { word, NULL };
   const Link *link = NULL;

   if( memory->linkCount > 0 )
      link = bsearch( &asked, memory->links, memory->linkCount, sizeof( asked ), compareLinks );
   return link != NULL ? link->root : word;
}

/* Any text is matched by NULL. */
static int isEqual( const char *text, const char *asked )
{
   return asked == NULL || adg_compare_text( text, asked ) == 0;
}

static int isSameWord( const AdgMemory *memory, const char *text, const char *asked )
{
   return isEqual( text, asked ) ||
          ( memory->linkCount > 0 && adg_compare_text( rootOf( memory, text ), rootOf( memory, asked ) ) == 0 );
}

/* The words of an experience that joins them are compared as they are, in any order. */
static int matches( const AdgMemory *memory, const AdgExperience *item, int64_t from, int64_t to, const char *subject,
                    const char *relation, const char *object )
{
   if( item->when < from || item->when > to )
      return 0;
   if( joinsWords( item ) )
      return isEqual( item->relation, relation ) &&
             ( ( isEqual( item->subject, subject ) && isEqual( item->object, object ) ) ||
               ( isEqual( item->object, subject ) && isEqual( item->subject, object ) ) );
   return isSameWord( memory, item->relation, relation ) && isSameWord( memory, item->subject, subject ) &&
          isSameWord( memory, item->object, object );
}

static char *readAll( FILE *file, size_t *size )
{
   size_t capacity = 65536;
   char *data      = malloc( capacity );

   *size = 0;
   while( data != NULL )
   {
      size_t got = fread( data + *size, 1, capacity - *size - 1, file );
      char *bigger;

      *size += got;
      if( got == 0 )
      {
         if( ferror( file ) )
            break;
         data[ *size ] = '\0';
         return data;
      }
      if( *size < capacity - 1 )
         continue;
      capacity *= 2;
      bigger = realloc( data, capacity );
      if( bigger == NULL )
         break;
      data = bigger;
   }
   free( data );
   return NULL;
}

static uint64_t sumOf( const char *data, size_t size )
{
   uint64_t sum = UINT64_C( 14695981039346656037 );

   for( size_t i = 0; i < size; ++i )
      sum = ( sum ^ ( unsigned char )data[ i ] ) * UINT64_C( 1099511628211 );
   return sum;
}

/* A file that does not exist has the same sum as an empty one. */
static int sumFile( const char *path, uint64_t *sum )
{
   FILE *file = adg_file_open( path, "rb" );
   size_t size;
   char *data;

   *sum = sumOf( NULL, 0 );
   if( file == NULL )
      return errno == ENOENT;
   data = readAll( file, &size );
   fclose( file );
   if( data == NULL )
      return 0;
   *sum = sumOf( data, size );
   free( data );
   return 1;
}

/* 1 is returned when the experience does not fit in the format 1. */
static int needsDetails( const AdgExperience *item )
{
   return item->object[ 0 ] == '\0' || isDated( item ) || item->with[ 0 ] != '\0' || item->chat[ 0 ] != '\0';
}

static void writeDetail( FILE *file, const char *name, const char *text )
{
   if( text[ 0 ] == '\0' )
      return;
   fprintf( file, "\t%s=", name );
   writeText( file, text );
}

/* The file in the old format is left under another name. There is nothing to be left when it does not exist yet. */
static int keepOld( const AdgMemory *memory )
{
   FILE *file = adg_file_open( memory->path, "rb" );
   size_t size;
   char *data, *temporary;

   if( file == NULL )
      return errno == ENOENT;
   data = readAll( file, &size );
   fclose( file );
   if( data == NULL )
      return 0;
   file = adg_temp_open( memory->oldPath, &temporary );
   if( file != NULL )
      fwrite( data, 1, size, file );
   free( data );
   return file != NULL && adg_temp_close( file, memory->oldPath, temporary );
}

/*
 * Everything except skip is written to a new file, which then replaces the old one,
 * so the memory is not damaged by an interrupted save. Nothing is saved when the file was
 * changed by another program after it was read, because that change would be lost.
 */
static int save( AdgMemory *memory, const AdgExperience *skip )
{
   uint64_t sum;
   char *temporary;
   int version = memory->version;
   FILE *file  = adg_temp_open( memory->path, &temporary );

   if( file == NULL )
      return 0;
   if( !sumFile( memory->path, &sum ) || sum != memory->sum )
      return adg_temp_close( file, NULL, temporary );

   for( size_t i = 0; i < memory->count; ++i )
      if( &memory->items[ i ] != skip && needsDetails( &memory->items[ i ] ) )
         version = 2;
   if( version != memory->version && !keepOld( memory ) )
      return adg_temp_close( file, NULL, temporary );

   fprintf( file, "adagio\t%d\t%" PRIu64 "\n", version, memory->nextId );
   for( size_t i = 0; i < memory->count; ++i )
   {
      const AdgExperience *item = &memory->items[ i ];

      if( item == skip )
         continue;
      fprintf( file, "%" PRIu64 "\t%" PRId64 "\t%d\t%d\t", item->id, item->when, ( int )item->kind, item->positive );
      writeText( file, item->source );
      fputc( '\t', file );
      writeText( file, item->subject );
      fputc( '\t', file );
      writeText( file, item->relation );
      fputc( '\t', file );
      writeText( file, item->object );
      writeDetail( file, "from", item->from );
      writeDetail( file, "until", item->until );
      writeDetail( file, "with", item->with );
      writeDetail( file, "chat", item->chat );
      fputc( '\n', file );
   }

   if( fflush( file ) != 0 || !sumFile( temporary, &sum ) )
      return adg_temp_close( file, NULL, temporary );
   if( !adg_temp_close( file, memory->path, temporary ) )
      return 0;
   memory->sum     = sum;
   memory->version = version;
   return 1;
}

/* ---- loading ---- */

static int parseUnsigned( const char *text, uint64_t *value )
{
   char *end;

   if( text[ 0 ] < '0' || text[ 0 ] > '9' )
      return 0;
   errno  = 0;
   *value = strtoull( text, &end, 10 );
   return errno == 0 && *end == '\0';
}

static int parseSigned( const char *text, int64_t *value )
{
   char *end;
   const char *digits = text[ 0 ] == '-' ? text + 1 : text;

   if( digits[ 0 ] < '0' || digits[ 0 ] > '9' )
      return 0;
   errno  = 0;
   *value = strtoll( text, &end, 10 );
   return errno == 0 && *end == '\0';
}

/* The line is cut at tabs. The number of fields is returned, or limit + 1 when there are more. */
static size_t split( char *line, char **fields, size_t limit )
{
   size_t count = 0;

   for( ;; )
   {
      char *tab = strchr( line, '\t' );

      if( count == limit )
         return limit + 1;
      fields[ count++ ] = line;
      if( tab == NULL )
         return count;
      *tab = '\0';
      line = tab + 1;
   }
}

/* What was found in a line. */
enum
{
   LINE_GOOD,
   LINE_DAMAGED,
   LINE_NEWER,    /* it is from a newer version of the library */
   LINE_NO_MEMORY
};

/* The version is checked before the number of fields, because a newer header may have more of them. */
static int parseHeader( AdgMemory *memory, char *line )
{
   char *fields[ 3 ];
   size_t count = split( line, fields, 3 );
   uint64_t version;

   if( count < 2 || strcmp( fields[ 0 ], "adagio" ) != 0 || !parseUnsigned( fields[ 1 ], &version ) )
      return LINE_DAMAGED;
   if( version > 2 )
      return LINE_NEWER;
   memory->version = ( int )version;
   return version > 0 && count == 3 && parseUnsigned( fields[ 2 ], &memory->nextId ) && memory->nextId > 0
             ? LINE_GOOD
             : LINE_DAMAGED;
}

/* A detail is a name and a text, and every one can be given only once. */
static int parseDetail( AdgExperience *item, char *field )
{
   static const char *names[] = { "from", "until", "with", "chat" };
   char **places[]            = { &item->from, &item->until, &item->with, &item->chat };
   char *text                 = strchr( field, '=' );

   if( text == NULL )
      return LINE_DAMAGED;
   *text++ = '\0';
   for( size_t i = 0; i < DETAIL_COUNT; ++i )
      if( strcmp( field, names[ i ] ) == 0 )
      {
         if( *places[ i ] != NULL || !unescape( text ) || !isFilled( text ) )
            return LINE_DAMAGED;
         *places[ i ] = text;
         return LINE_GOOD;
      }
   return isFilled( field ) ? LINE_NEWER : LINE_DAMAGED;
}

static int parseItem( AdgMemory *memory, char *line )
{
   char *fields[ FIELD_COUNT + DETAIL_COUNT ];
   size_t limit       = FIELD_COUNT + ( memory->version > 1 ? DETAIL_COUNT : 0 );
   size_t count       = split( line, fields, limit );
   AdgExperience item = { 0 };
   uint64_t kind, positive;
   int newer = 0;

   if( count < FIELD_COUNT || ( count > limit && memory->version == 1 ) )
      return LINE_DAMAGED;
   if( !parseUnsigned( fields[ 0 ], &item.id ) || !parseSigned( fields[ 1 ], &item.when ) ||
       !parseUnsigned( fields[ 2 ], &kind ) || !parseUnsigned( fields[ 3 ], &positive ) )
      return LINE_DAMAGED;
   if( item.id == 0 || item.id >= memory->nextId || kind < ADG_HEARD || positive > 1 )
      return LINE_DAMAGED;
   if( memory->count > 0 && item.id <= memory->items[ memory->count - 1 ].id )
      return LINE_DAMAGED;
   if( kind > ADG_DECIDED )
      return memory->version > 1 ? LINE_NEWER : LINE_DAMAGED;
   for( size_t i = 4; i < FIELD_COUNT; ++i )
      if( !unescape( fields[ i ] ) )
         return LINE_DAMAGED;

   item.kind     = ( AdgKind )kind;
   item.positive = ( int )positive;
   item.source   = fields[ 4 ];
   item.subject  = fields[ 5 ];
   item.relation = fields[ 6 ];
   item.object   = fields[ 7 ];
   for( size_t i = FIELD_COUNT; i < count && i < limit; ++i )
   {
      int found = parseDetail( &item, fields[ i ] );

      if( found == LINE_DAMAGED )
         return found;
      newer = newer || found == LINE_NEWER;
   }
   if( newer || count > limit ) /* more details than are known here */
      return LINE_NEWER;
   if( !isValid( &item ) || ( memory->version == 1 && !isFilled( item.object ) ) )
      return LINE_DAMAGED;
   return addItem( memory, &item ) ? LINE_GOOD : LINE_NO_MEMORY;
}

static int load( AdgMemory *memory, size_t *badLine )
{
   FILE *file = adg_file_open( memory->path, "rb" );
   size_t size, number = 0;
   char *data, *line, *next;

   memory->sum = sumOf( NULL, 0 );
   if( file == NULL )
      return errno == ENOENT;
   data = readAll( file, &size );
   fclose( file );
   if( data == NULL )
      return 0;
   memory->sum = sumOf( data, size );

   line = data;
   if( strncmp( line, "\xEF\xBB\xBF", 3 ) == 0 ) /* byte order mark */
      line += 3;

   for( ; line != NULL; line = next )
   {
      char *end = strchr( line, '\n' );
      size_t length;
      int result;

      number++;
      next = NULL;
      if( end != NULL )
      {
         *end = '\0';
         next = end + 1;
      }
      else if( line + strlen( line ) != data + size ) /* zero byte inside the file */
      {
         *badLine = number;
         break;
      }

      length = strlen( line );
      if( length > 0 && line[ length - 1 ] == '\r' )
         line[ --length ] = '\0';
      if( length == 0 && number > 1 )
         continue;

      result = number == 1 ? parseHeader( memory, line ) : parseItem( memory, line );
      if( result != LINE_GOOD )
      {
         if( result != LINE_NO_MEMORY )
            *badLine = result == LINE_NEWER ? ADG_BAD_VERSION : number;
         free( data );
         return 0;
      }
   }

   free( data );
   return *badLine == 0;
}

/* ---- notes ---- */

/* In both files a number and its time are kept for an experience. */
static void setNote( AdgExperience *item, int asked, int64_t when, uint64_t number )
{
   if( asked )
   {
      item->asked   = number;
      item->askedAt = when;
   }
   else
   {
      item->recalled = number;
      item->used     = when;
   }
}

/*
 * A note about a forgotten experience is left out. So is a note from before the experience,
 * which is left in the file by an older memory with the same path.
 */
static int parseNote( AdgMemory *memory, char *line, int asked )
{
   char *fields[ 3 ];
   uint64_t id, number;
   int64_t when;
   AdgExperience *item;

   if( split( line, fields, 3 ) != 3 || !parseUnsigned( fields[ 0 ], &id ) || !parseSigned( fields[ 1 ], &when ) ||
       !parseUnsigned( fields[ 2 ], &number ) )
      return 0;
   item = findId( memory, id );
   if( item != NULL && when >= item->when )
      setNote( item, asked, when, number );
   return 1;
}

static int loadNotes( AdgMemory *memory, const char *path, const char *header, int asked )
{
   FILE *file = adg_file_open( path, "rb" );
   size_t size, number = 0;
   char *data, *line, *next;
   int done;

   if( file == NULL )
      return errno == ENOENT;
   data = readAll( file, &size );
   fclose( file );
   if( data == NULL )
      return 0;

   done = strlen( data ) == size;
   for( line = data; done && line != NULL; line = next )
   {
      char *end = strchr( line, '\n' );
      size_t length;

      next = end != NULL ? end + 1 : NULL;
      if( end != NULL )
         *end = '\0';
      length = strlen( line );
      if( length > 0 && line[ length - 1 ] == '\r' )
         line[ --length ] = '\0';

      if( number++ == 0 )
         done = strcmp( line, header ) == 0;
      else if( length > 0 )
         done = parseNote( memory, line, asked );
   }
   free( data );

   for( size_t i = 0; !done && i < memory->count; ++i )
      setNote( &memory->items[ i ], asked, 0, 0 );
   return done;
}

/* ---- facts ---- */

/*
 * The experiences of one statement, counted in the order in which they were saved. The words
 * of other people are counted apart from those of the user, and so are plans. After a decision
 * those before it are counted only when they agree with it.
 */
typedef struct
{
   size_t confirmed;
   size_t denied;
   size_t othersYes;
   size_t othersNo;
   size_t plannedYes;
   size_t plannedNo;
   size_t guessedYes;
   size_t guessedNo;
   int    settled;
} Count;

static void countItem( Count *count, const AdgExperience *item )
{
   const size_t yes = item->positive ? 1 : 0;
   const size_t no  = 1 - yes;

   if( item->kind == ADG_ASSUMED )
   {
      count->guessedYes += yes;
      count->guessedNo += no;
      return;
   }
   if( isPlan( item ) )
   {
      if( item->kind == ADG_DECIDED )
         count->plannedYes = count->plannedNo = 0;
      count->plannedYes += yes;
      count->plannedNo += no;
      return;
   }
   if( item->kind == ADG_DECIDED )
   {
      count->confirmed *= yes;
      count->denied *= no;
      count->othersYes = count->othersNo = 0;
      count->settled   = 1;
   }
   else if( strcmp( item->source, ADG_USER ) != 0 )
   {
      count->othersYes += yes;
      count->othersNo += no;
      return;
   }
   count->confirmed += yes;
   count->denied += no;
}

static AdgFact factOf( const Count *count )
{
   AdgFact fact = { 0 };

   fact.confirmed = count->confirmed;
   fact.denied    = count->denied;
   fact.othersYes = count->othersYes;
   fact.othersNo  = count->othersNo;
   if( fact.confirmed + fact.denied == 0 && fact.othersYes + fact.othersNo > 0 )
   {
      fact.reported  = 1;
      fact.confirmed = fact.othersYes;
      fact.denied    = fact.othersNo;
   }
   else if( fact.confirmed + fact.denied == 0 && count->plannedYes + count->plannedNo > 0 )
   {
      fact.planned   = 1;
      fact.confirmed = count->plannedYes;
      fact.denied    = count->plannedNo;
   }
   else if( fact.confirmed + fact.denied == 0 && count->guessedYes + count->guessedNo > 0 )
   {
      fact.assumed   = 1;
      fact.confirmed = count->guessedYes;
      fact.denied    = count->guessedNo;
   }

   if( fact.confirmed > 0 && fact.denied > 0 )
      fact.answer = ADG_CONFLICT;
   else if( fact.confirmed > 0 )
      fact.answer = ADG_YES;
   else if( fact.denied > 0 )
      fact.answer = ADG_NO;

   if( ( fact.answer == ADG_YES || fact.answer == ADG_NO ) && !fact.assumed && !fact.reported && !fact.planned )
   {
      size_t agreeing = fact.confirmed + fact.denied;

      fact.certainty = count->settled ? 100 : ( int )( 100 * agreeing / ( agreeing + 1 ) );
   }
   return fact;
}

/* ---- joined words ---- */

/* The place of the word is returned. It is added when it is not there yet. */
static size_t addWord( Link *links, size_t *count, const char *word )
{
   for( size_t i = 0; i < *count; ++i )
      if( adg_compare_text( links[ i ].word, word ) == 0 )
         return i;
   links[ *count ].word = links[ *count ].root = word;
   return ( *count )++;
}

/*
 * The groups of joined words are made from all experiences except skip. They are made before
 * a change is saved and put in the memory after it. 0 is returned when no memory is left.
 */
static int makeLinks( const AdgMemory *memory, const AdgExperience *skip, Link **links, size_t *count )
{
   const AdgExperience **items;
   size_t found = 0;

   *links = NULL;
   *count = 0;
   for( size_t i = 0; i < memory->count; ++i )
      found += &memory->items[ i ] != skip && joinsWords( &memory->items[ i ] );
   if( found == 0 )
      return 1;

   items  = malloc( found * sizeof( *items ) );
   *links = malloc( 2 * found * sizeof( **links ) );
   if( items == NULL || *links == NULL )
   {
      free( items );
      free( *links );
      *links = NULL;
      return 0;
   }
   found = 0;
   for( size_t i = 0; i < memory->count; ++i )
      if( &memory->items[ i ] != skip && joinsWords( &memory->items[ i ] ) )
         items[ found++ ] = &memory->items[ i ];

   for( size_t i = 0; i < found; ++i )
   {
      Count pair = { 0 };
      AdgFact fact;
      const char *from, *to;

      for( size_t j = 0; j < found; ++j )
         if( matches( memory, items[ j ], INT64_MIN, INT64_MAX, items[ i ]->subject, ADG_SAME, items[ i ]->object ) )
            countItem( &pair, items[ j ] );
      fact = factOf( &pair );
      if( fact.answer != ADG_YES || fact.assumed || fact.reported )
         continue;
      to   = ( *links )[ addWord( *links, count, items[ i ]->subject ) ].root;
      from = ( *links )[ addWord( *links, count, items[ i ]->object ) ].root;
      for( size_t j = 0; j < *count; ++j )
         if( ( *links )[ j ].root == from )
            ( *links )[ j ].root = to;
   }
   free( items );
   qsort( *links, *count, sizeof( **links ), compareLinks );
   return 1;
}

static void setLinks( AdgMemory *memory, Link *links, size_t count )
{
   free( memory->links );
   memory->links     = links;
   memory->linkCount = count;
}

/* ---- similar words ---- */

/*
 * The next letter of a word, always as a small one. Polish letters that change into others
 * in the forms of one word are made equal: mąż and męża, stół and stołu, koń and konia. It also
 * joins words written without them. 0 is returned at the end of the word.
 */
static unsigned nextLetter( const char **text, const char *end )
{
   const unsigned char *bytes = ( const unsigned char * )*text;
   const unsigned char *stop  = ( const unsigned char * )end;
   unsigned letter;

   if( bytes >= stop )
      return 0;
   letter = smallByte( 0, *bytes++ );
   for( ; bytes < stop && ( *bytes & 0xC0 ) == 0x80; ++bytes )
      letter = letter << 8 | smallByte( bytes[ -1 ], *bytes );
   *text = ( const char * )bytes;

   switch( letter )
   {
      case 0xC485: /* a, e with a tail */
      case 0xC499:
         return 'e';
      case 0xC3B3:
         return 'o';
      case 0xC487:
         return 'c';
      case 0xC582:
         return 'l';
      case 0xC584:
         return 'n';
      case 0xC59B:
         return 's';
      case 0xC5BA:
      case 0xC5BC:
         return 'z';
      default:
         return letter;
   }
}

/* The letters of a word are put in letters. 0 is returned when there are too many of them, or a digit. */
static size_t readLetters( const char *word, size_t size, unsigned letters[ LETTERS ] )
{
   const char *end = word + size;
   size_t count    = 0;
   unsigned letter;

   while( ( letter = nextLetter( &word, end ) ) != 0 )
   {
      if( count == LETTERS || ( letter >= '0' && letter <= '9' ) )
         return 0;
      letters[ count++ ] = letter;
   }
   return count;
}

/*
 * In some Polish words "e" is lost when they get an ending: pies and psem, sen and snu, lew and
 * lwa. 1 is returned when first is such a word and second is its form with one of the endings.
 */
static int losesVowel( const unsigned *first, size_t firstCount, const unsigned *second, size_t secondCount )
{
   static const char *endings[] = { "a",  "u",  "y",   "i",   "e",   "em",  "ie",  "om",  "ow",
                                    "ia", "iu", "iem", "iom", "ami", "ach", "owi", "iami", "iach" };
   size_t stem = firstCount >= 3 ? firstCount - 2 : 0;

   if( stem == 0 || first[ stem ] != 'e' )
      return 0;
   if( stem > 1 && first[ stem - 1 ] == 'i' )
      stem--;
   if( secondCount < stem + 2 || second[ stem ] != first[ firstCount - 1 ] )
      return 0;
   for( size_t i = 0; i < stem; ++i )
      if( first[ i ] != second[ i ] )
         return 0;

   second += stem + 1;
   secondCount -= stem + 1;
   for( size_t i = 0; i < sizeof( endings ) / sizeof( *endings ); ++i )
   {
      size_t same = 0;

      while( same < secondCount && endings[ i ][ same ] != '\0' && ( unsigned )endings[ i ][ same ] == second[ same ] )
         same++;
      if( same == secondCount && endings[ i ][ same ] == '\0' )
         return 1;
   }
   return 0;
}

/*
 * The words have the same beginning of at least 2 letters, and no ending is longer than it. A word
 * of 2 letters has no other forms, so "Ja" is not similar to "Jan".
 * Words with digits are never similar, because 2026 and 2027 are two different things. The
 * number of letters in both endings is stored in distance.
 */
static int areSimilarWords( const char *first, size_t firstSize, const char *second, size_t secondSize,
                            size_t *distance )
{
   unsigned a[ LETTERS ], b[ LETTERS ];
   size_t firstCount  = readLetters( first, firstSize, a );
   size_t secondCount = readLetters( second, secondSize, b );
   size_t common      = 0;

   if( firstCount == 0 || secondCount == 0 )
      return 0;
   while( common < firstCount && common < secondCount && a[ common ] == b[ common ] )
      common++;
   *distance = firstCount + secondCount - 2 * common;
   return ( common >= 2 && firstCount > 2 && secondCount > 2 && firstCount <= 2 * common &&
            secondCount <= 2 * common ) ||
          losesVowel( a, firstCount, b, secondCount ) || losesVowel( b, secondCount, a, firstCount );
}

/* The texts have the same number of words, and exactly one of them has another ending. */
static int areSimilar( const char *first, const char *second, size_t *distance )
{
   int different = 0;

   for( ;; )
   {
      size_t firstSize  = strcspn( first, " " );
      size_t secondSize = strcspn( second, " " );

      if( firstSize != secondSize || commonBytes( first, second ) < firstSize )
      {
         if( ++different > 1 || !areSimilarWords( first, firstSize, second, secondSize, distance ) )
            return 0;
      }
      first += firstSize;
      second += secondSize;
      if( *first == '\0' || *second == '\0' )
         return *first == *second && different == 1;
      first++;
      second++;
   }
}

/* How well a word fits the best of the words of a text: 2 for the same word, 1 for a similar one. */
static int fitOf( const AdgMemory *memory, const char *word, const char *text )
{
   char part[ 256 ];
   size_t distance;
   int fit = 0;

   for( text += strspn( text, MARKS ); *text != '\0'; text += strspn( text, MARKS ) )
   {
      size_t size = strcspn( text, MARKS );

      if( size < sizeof( part ) )
      {
         memcpy( part, text, size );
         part[ size ] = '\0';
         if( isSameWord( memory, part, word ) )
            return 2;
         if( areSimilarWords( part, size, word, strlen( word ), &distance ) )
            fit = 1;
      }
      text += size;
   }
   return fit;
}

/* ---- statements ---- */

/* An experience with the words by which it is compared. */
typedef struct
{
   const AdgExperience *item;
   const char *subject;
   const char *relation;
   const char *object;
   const char *event;
} Key;

static Key keyOf( const AdgMemory *memory, const AdgExperience *item )
{
   Key key = { item, item->subject, item->relation, item->object, eventOf( item ) };

   if( !joinsWords( item ) )
   {
      key.subject  = rootOf( memory, item->subject );
      key.relation = rootOf( memory, item->relation );
      key.object   = rootOf( memory, item->object );
   }
   else if( adg_compare_text( item->subject, item->object ) > 0 ) /* the order of joined words does not matter */
   {
      key.subject = item->object;
      key.object  = item->subject;
   }
   return key;
}

static int compareTexts( const Key *first, const Key *second )
{
   int order = adg_compare_text( first->object, second->object );

   if( order == 0 )
      order = adg_compare_text( first->relation, second->relation );
   if( order == 0 )
      order = adg_compare_text( first->subject, second->subject );
   if( order == 0 )
      order = strcmp( first->event, second->event );
   return order;
}

/* The experiences of one statement are put together, in the order in which they were saved. */
static int compareKeys( const void *a, const void *b )
{
   const Key *first  = a;
   const Key *second = b;
   int order         = compareTexts( first, second );

   if( order == 0 )
      order = first->item->id < second->item->id ? -1 : first->item->id > second->item->id;
   return order;
}

/*
 * What was so is ended by something said about a later time: "Ala mieszka w Krakowie" by "Ala nie
 * mieszka w Krakowie od 2025", and also by "Ala mieszka w Krakowie do 2024". 1 is returned when it
 * had ended before the given day. Nobody else can end what the user has said.
 */
static int isClosed( const Key *keys, size_t size, const AdgExperience *item, int64_t day )
{
   for( size_t i = 0; i < size; ++i )
   {
      const AdgExperience *other = keys[ i ].item;

      if( !isDated( other ) || other->kind == ADG_ASSUMED ||
          ( strcmp( other->source, ADG_USER ) != 0 && strcmp( other->source, item->source ) != 0 ) )
         continue;
      if( other->positive != item->positive )
      {
         if( other->from[ 0 ] != '\0' && other->begins <= day && other->ends >= day && item->begins < other->begins )
            return 1;
      }
      else if( other->until[ 0 ] != '\0' && !adg_is_event( other ) && other->ends < day && item->until[ 0 ] == '\0' &&
               item->begins <= other->ends )
         return 1;
   }
   return 0;
}

static int isAnyDated( const Key *keys, size_t size )
{
   for( size_t i = 0; i < size; ++i )
      if( isDated( keys[ i ].item ) )
         return 1;
   return 0;
}

/* The experiences are counted that say how it was on the given day. They are in the order in which they were saved. */
static Count countAt( const Key *keys, size_t size, int64_t day )
{
   int dated   = isAnyDated( keys, size );
   Count count = { 0 };

   for( size_t i = 0; i < size; ++i )
   {
      const AdgExperience *item = keys[ i ].item;

      if( item->begins > day || item->ends < day )
         continue;
      if( !dated || !isClosed( keys, size, item, day ) )
         countItem( &count, item );
      else if( item->kind == ADG_DECIDED )
         count = ( Count ){ 0 };
   }
   return count;
}

static int isCounted( const Count *count )
{
   return count->confirmed + count->denied + count->othersYes + count->othersNo + count->plannedYes + count->plannedNo +
             count->guessedYes + count->guessedNo > 0;
}

/* The last day of the time for which it was planned, when the answer on the given day is only a plan. */
static int64_t dueOf( const Key *keys, size_t size, int64_t day )
{
   int64_t due = INT64_MIN;

   for( size_t i = 0; i < size; ++i )
   {
      const AdgExperience *item = keys[ i ].item;
      int64_t first, last;

      if( isPlan( item ) && item->begins <= day && item->ends >= day && adg_days( item->from, &first, &last ) &&
          last > due )
         due = last;
   }
   return due;
}

static AdgFact factAt( const Key *keys, size_t size, int64_t day, const Count *count )
{
   AdgFact fact = factOf( count );

   if( fact.planned )
      fact.due = dueOf( keys, size, day );
   return fact;
}

/* The last day before the given one that something is known about, or INT64_MIN. */
static int64_t dayBefore( const Key *keys, size_t size, int64_t day )
{
   int64_t before = INT64_MIN;

   for( size_t i = 0; i < size; ++i )
      if( keys[ i ].item->ends < day && keys[ i ].item->ends > before )
         before = keys[ i ].item->ends;
   return before;
}

/*
 * The answer as it is today. When nothing is known about today, the last day before it is taken,
 * and then the first one after it. Today is never earlier than what was already said, also when
 * the clock was put back.
 */
static AdgFact judge( const Key *keys, size_t size, int64_t today )
{
   int64_t after = INT64_MAX;
   int64_t day;
   int ended = 0;
   Count count;
   AdgFact fact;

   for( size_t i = 0; i < size; ++i )
      if( !isDated( keys[ i ].item ) && keys[ i ].item->said > today )
         today = keys[ i ].item->said;
   day   = today;
   count = countAt( keys, size, day );
   while( !isCounted( &count ) && ( day = dayBefore( keys, size, day ) ) != INT64_MIN )
      count = countAt( keys, size, day );
   for( size_t i = 0; i < size; ++i )
   {
      const AdgExperience *item = keys[ i ].item;

      ended = ended || ( day != INT64_MIN && day < today && item->ends == day && !adg_is_event( item ) );
      if( item->begins > today && item->begins < after )
         after = item->begins;
   }
   if( !isCounted( &count ) && after != INT64_MAX )
   {
      day   = after;
      count = countAt( keys, size, day );
   }
   fact       = factAt( keys, size, day, &count );
   fact.ended = ended;
   return fact;
}

/* The answer for the time from first to last, taken as late in it as possible. 0 is returned when there is none. */
static int judgeBetween( const Key *keys, size_t size, int64_t first, int64_t last, AdgFact *fact )
{
   for( int64_t day = last; day >= first && day != INT64_MIN; day = dayBefore( keys, size, day ) )
   {
      Count count = countAt( keys, size, day );

      if( isCounted( &count ) )
      {
         *fact = factAt( keys, size, day, &count );
         return 1;
      }
   }
   return 0;
}

/* The experiences of the first statement of the sorted keys are counted. */
static size_t sizeOf( const Key *keys, size_t limit )
{
   size_t size = 1;

   while( size < limit && compareTexts( &keys[ size ], &keys[ 0 ] ) == 0 )
      size++;
   return size;
}

/* All the experiences given are of one statement, and its answer is known. */
static AdgStatement joinItems( const Key *keys, size_t size, const AdgFact *fact )
{
   AdgStatement joined = { 0 };

   joined.first = keys[ 0 ].item;
   joined.saved = keys[ 0 ].item->when;
   joined.fact  = *fact;
   joined.count = size;
   for( size_t i = 0; i < size; ++i )
   {
      const AdgExperience *item = keys[ i ].item;

      if( item->when > joined.saved )
         joined.saved = item->when;
      if( item->recalled > 0 && ( joined.recalled == 0 || item->used > joined.used ) )
         joined.used = item->used;
      if( item->recalled > joined.recalled )
         joined.recalled = item->recalled;
      if( item->askedAt != 0 && ( joined.askedAt == 0 || item->askedAt > joined.askedAt ) )
      {
         joined.askedAt = item->askedAt;
         joined.asked   = item->asked;
      }
   }
   joined.outdated = joined.count - joined.fact.confirmed - joined.fact.denied;
   if( !joined.fact.reported )
      joined.outdated -= joined.fact.othersYes + joined.fact.othersNo;
   return joined;
}

/*
 * The matching experiences not later than until, with those of one statement put together.
 * Joined words are taken only when they are asked for. NULL is returned when no memory is left.
 */
static Key *sortKeys( const AdgMemory *memory, int64_t until, const char *subject, const char *relation,
                      const char *object, int joined, size_t *count )
{
   Key *keys = malloc( ( memory->count + 1 ) * sizeof( *keys ) );

   *count = 0;
   if( keys == NULL )
      return NULL;
   for( size_t i = 0; i < memory->count; ++i )
   {
      const AdgExperience *item = &memory->items[ i ];

      if( ( joined || !joinsWords( item ) ) && matches( memory, item, INT64_MIN, until, subject, relation, object ) )
         keys[ ( *count )++ ] = keyOf( memory, item );
   }
   qsort( keys, *count, sizeof( *keys ), compareKeys );
   return keys;
}

/* Every statement of the sorted keys is listed once, as it is today. NULL is returned when no memory is left. */
static AdgStatement *joinKeys( const Key *keys, size_t keyCount, int64_t today, size_t *count )
{
   AdgStatement *list = malloc( ( keyCount + 1 ) * sizeof( *list ) );
   size_t size;

   *count = 0;
   for( size_t i = 0; list != NULL && i < keyCount; i += size )
   {
      AdgFact fact;

      size                 = sizeOf( &keys[ i ], keyCount - i );
      fact                 = judge( &keys[ i ], size, today );
      list[ ( *count )++ ] = joinItems( &keys[ i ], size, &fact );
   }
   return list;
}

static AdgStatement *listStatements( const AdgMemory *memory, int64_t today, size_t *count )
{
   size_t keyCount;
   Key *keys          = sortKeys( memory, INT64_MAX, NULL, NULL, NULL, 1, &keyCount );
   AdgStatement *list = NULL;

   *count = 0;
   if( keys != NULL )
      list = joinKeys( keys, keyCount, today, count );
   free( keys );
   return list;
}

/* What was known at a given time is told as on that day, and what is known now as today. */
static int64_t dayFor( int64_t until )
{
   return adg_day_of( until == INT64_MAX ? ( int64_t )time( NULL ) : until );
}

/* The time when the statement was saved or used for the last time. */
static int64_t lastTime( const AdgStatement *statement )
{
   return statement->recalled > 0 && statement->used > statement->saved ? statement->used : statement->saved;
}

/*
 * Every experience and every use adds 1 to the strength. Half of it is lost in every MONTH
 * since the last one, evenly within the MONTH.
 */
static double strengthAt( const AdgStatement *statement, int64_t now )
{
   double strength = ( double )statement->count + ( double )statement->recalled;
   double unused   = ( double )now - ( double )lastTime( statement );

   for( ; unused >= MONTH && strength > 0; unused -= MONTH )
      strength /= 2;
   return unused > 0 ? strength * ( 1 - unused / ( 2.0 * MONTH ) ) : strength;
}

/* The more important statement comes first. */
static int compareStatements( const void *a, const void *b )
{
   const AdgStatement *one   = a;
   const AdgStatement *other = b;
   int conflict              = one->fact.answer == ADG_CONFLICT;

   if( conflict != ( other->fact.answer == ADG_CONFLICT ) )
      return conflict ? -1 : 1;
   if( one->strength != other->strength )
      return one->strength > other->strength ? -1 : 1;
   if( lastTime( one ) != lastTime( other ) )
      return lastTime( one ) > lastTime( other ) ? -1 : 1;
   return one->first->id < other->first->id ? -1 : one->first->id > other->first->id;
}

/* The place of an answer on the list of answers. */
static int rankOf( const AdgStatement *statement )
{
   if( statement->fact.answer == ADG_YES )
      return statement->fact.ended ? 2 : 0;
   return statement->fact.answer == ADG_CONFLICT ? 1 : 3;
}

/* An event comes in the order in which the events happened, and not in which they were told. */
static int64_t timeOf( const AdgStatement *statement )
{
   return adg_is_event( statement->first ) ? statement->first->begins * 24 * 60 * 60 : statement->saved;
}

static int compareAnswers( const void *a, const void *b )
{
   const AdgStatement *one   = a;
   const AdgStatement *other = b;

   if( rankOf( one ) != rankOf( other ) )
      return rankOf( one ) - rankOf( other );
   if( timeOf( one ) != timeOf( other ) )
      return timeOf( one ) > timeOf( other ) ? -1 : 1;
   if( one->saved != other->saved )
      return one->saved > other->saved ? -1 : 1;
   return one->first->id > other->first->id ? -1 : one->first->id < other->first->id;
}

/* A statement with the points given to it for the words it shares with the searched ones. */
typedef struct
{
   AdgStatement statement;
   double       points;
   int          fit;
} Match;

static int compareMatches( const void *a, const void *b )
{
   const Match *one   = a;
   const Match *other = b;

   if( one->points != other->points )
      return one->points > other->points ? -1 : 1;
   return compareAnswers( &one->statement, &other->statement );
}

/* The word is looked for in all experiences of a statement, also in the names of those who said it or were there. */
static int fitStatement( const AdgMemory *memory, const char *word, const Key *keys, size_t count )
{
   int fit = 0;

   for( size_t i = 0; i < count && fit < 2; ++i )
   {
      const AdgExperience *item = keys[ i ].item;
      const char *texts[]       = { item->subject, item->relation, item->object, item->with,
                                    strcmp( item->source, ADG_USER ) != 0 ? item->source : "" };

      for( size_t j = 0; j < sizeof( texts ) / sizeof( *texts ); ++j )
      {
         int one = fitOf( memory, word, texts[ j ] );

         fit = one > fit ? one : fit;
      }
   }
   return fit;
}

/* ---- questions ---- */

static int isUsedSince( const AdgStatement *statement, int64_t when )
{
   return statement->recalled > 0 && statement->used >= when;
}

/* A statement that was used in an answer or asked about is left alone for a while. */
static int isTouchedSince( const AdgStatement *statement, int64_t when )
{
   return isUsedSince( statement, when ) || ( statement->askedAt != 0 && statement->askedAt >= when );
}

static int64_t lastTouch( const AdgStatement *statement )
{
   int64_t last = lastTime( statement );

   return statement->askedAt != 0 && statement->askedAt > last ? statement->askedAt : last;
}

/* The user does not want to be asked about it, and nothing new has been said since then. */
static int isRefused( const AdgStatement *statement )
{
   return statement->asked >= NEVER && statement->saved <= statement->askedAt;
}

/* The pause after a question without an answer is doubled with every next one, up to 32 weeks. */
static int isPaused( const AdgStatement *statement, int64_t now, int64_t today )
{
   uint64_t times = statement->asked;

   if( statement->askedAt == 0 )
      return 0;
   if( times == 0 ) /* put off by the user */
      return statement->askedAt >= today;
   if( statement->saved > statement->askedAt )
      times = 1;
   return isRefused( statement ) || now - statement->askedAt < ( int64_t )WEEK << ( times < 6 ? times - 1 : 5 );
}

/* Every form is given, because "pies" and "piwo" are as similar to "pin" as "pinem" is. */
int adg_secret( const AdgMemory *memory, const char *text )
{
   static const char *words[] = { "hasło", "hasła", "hasłu", "hasłem", "haśle", "haseł", "hasłom", "hasłami",
                                  "hasłach", "pin", "pinu", "pinowi", "pinem", "pinie", "piny", "pinów", "pinom",
                                  "pinami", "pinach", "pins", "login", "loginu", "loginowi", "loginem", "loginie",
                                  "loginy", "loginów", "loginom", "loginami", "loginach", "logins", "password",
                                  "passwords", "passcode", "passcodes" };
   static const char marks[]  = MARKS "-";
   char part[ 32 ];

   for( text += strspn( text, marks ); *text != '\0'; text += strspn( text, marks ) )
   {
      size_t size = strcspn( text, marks );

      if( size < sizeof( part ) )
      {
         memcpy( part, text, size );
         part[ size ] = '\0';
         for( size_t i = 0; i < sizeof( words ) / sizeof( *words ); ++i )
            if( isSameWord( memory, part, words[ i ] ) )
               return 1;
      }
      text += size;
   }
   return 0;
}

static AdgNature natureOf( const AdgMemory *memory, const AdgExperience *item )
{
   return memory->natureOf != NULL ? memory->natureOf( memory, item ) : ADG_LASTING;
}

/*
 * A plan is asked about when its time has passed, unless it was called off. What was to be done is not asked
 * about when it is done. What has happened once, or is over, is asked about only when it is doubtful.
 */
static int isWorthAsking( const AdgMemory *memory, const AdgStatement *one, int64_t today )
{
   AdgNature nature = natureOf( memory, one->first );

   if( nature == ADG_PRIVATE || ( one->fact.answer == ADG_NO && ( one->fact.planned || nature == ADG_TO_DO ) ) )
      return 0;
   if( one->fact.planned )
      return one->fact.due < today;
   return one->fact.certainty == 0 || !( adg_is_event( one->first ) || one->fact.ended || nature == ADG_OVER );
}

/* 1 is returned when one is to be asked about before other. */
static int comesBefore( const AdgStatement *one, const AdgStatement *other, int64_t today )
{
   if( isTouchedSince( one, today ) != isTouchedSince( other, today ) )
      return isTouchedSince( other, today );
   if( one->fact.planned != other->fact.planned )
      return one->fact.planned;
   if( ( one->fact.answer == ADG_CONFLICT ) != ( other->fact.answer == ADG_CONFLICT ) )
      return one->fact.answer == ADG_CONFLICT;
   if( one->fact.certainty != other->fact.certainty )
      return one->fact.certainty < other->fact.certainty;
   if( lastTouch( one ) != lastTouch( other ) )
      return lastTouch( one ) < lastTouch( other );
   return one->first->id < other->first->id;
}

static int64_t startOfDay( int64_t when )
{
   time_t seconds   = ( time_t )when;
   struct tm *local = localtime( &seconds );
   struct tm day;
   time_t start;

   if( local == NULL )
      return when;
   day          = *local;
   day.tm_hour  = 0;
   day.tm_min   = 0;
   day.tm_sec   = 0;
   day.tm_isdst = -1;
   start        = mktime( &day );
   return start == ( time_t )-1 ? when : ( int64_t )start;
}

/* What can be the question of the day. A plan is asked about also when it was used lately. */
static int isForDay( const AdgStatement *one, int64_t now )
{
   return adg_can_ask( one, now, 1 ) && ( one->fact.planned || !isUsedSince( one, now - WEEK + 1 ) );
}

/* A number that looks random, always the same one for the same day (splitmix64). */
static uint64_t mixDay( int64_t day )
{
   uint64_t number = ( uint64_t )day + 0x9E3779B97F4A7C15u;

   number = ( number ^ ( number >> 30 ) ) * 0xBF58476D1CE4E5B9u;
   number = ( number ^ ( number >> 27 ) ) * 0x94D049BB133111EBu;
   return number ^ ( number >> 31 );
}

/* ---- public functions ---- */

AdgMemory *adg_open( const char *path, size_t *badLine )
{
   size_t ignored;
   AdgMemory *memory;

   if( badLine == NULL )
      badLine = &ignored;
   *badLine = 0;
   if( !isFilled( path ) )
      return NULL;

   memory = calloc( 1, sizeof( *memory ) );
   if( memory == NULL )
      return NULL;
   memory->nextId    = 1;
   memory->version   = 1;
   memory->path      = copyText( path );
   memory->oldPath   = joinText( path, ".1" );
   memory->usedPath  = joinText( path, ".used" );
   memory->askedPath = joinText( path, ".asked" );
   if( memory->path == NULL || memory->oldPath == NULL || memory->usedPath == NULL || memory->askedPath == NULL ||
       !load( memory, badLine ) || !makeLinks( memory, NULL, &memory->links, &memory->linkCount ) )
   {
      adg_close( memory );
      return NULL;
   }
   memory->usedLost  = !loadNotes( memory, memory->usedPath, USED_HEADER, 0 );
   memory->askedLost = !loadNotes( memory, memory->askedPath, ASKED_HEADER, 1 );
   return memory;
}

void adg_close( AdgMemory *memory )
{
   if( memory == NULL )
      return;
   for( size_t i = 0; i < memory->count; ++i )
      freeTexts( &memory->items[ i ] );
   free( memory->items );
   free( memory->links );
   free( memory->path );
   free( memory->oldPath );
   free( memory->usedPath );
   free( memory->askedPath );
   free( memory );
}

/* The texts are put together, and they are copied only when they are kept. */
static AdgExperience describe( int positive, const char *subject, const char *relation, const char *object,
                               const AdgDetails *details )
{
   AdgExperience item = { 0 };

   item.positive = positive != 0;
   item.subject  = ( char * )subject;
   item.relation = ( char * )relation;
   item.object   = ( char * )object;
   if( details != NULL )
   {
      item.from  = ( char * )details->from;
      item.until = ( char * )details->until;
      item.with  = ( char * )details->with;
      item.chat  = ( char * )details->chat;
   }
   return item;
}

uint64_t adg_remember_details( AdgMemory *memory, AdgKind kind, int positive, int64_t when, const char *source,
                               const char *subject, const char *relation, const char *object,
                               const AdgDetails *details )
{
   AdgExperience item = describe( positive, subject, relation, object, details );
   Link *links        = NULL;
   size_t linkCount;

   item.id     = memory->nextId;
   item.when   = when;
   item.kind   = kind;
   item.source = ( char * )source;
   if( kind < ADG_HEARD || kind > ADG_DECIDED || !isValid( &item ) )
      return 0;
   if( item.id == UINT64_MAX ) /* no next id would be left, and the saved file could not be opened again */
      return 0;
   if( !addItem( memory, &item ) )
      return 0;

   memory->nextId++;
   if( !makeLinks( memory, NULL, &links, &linkCount ) || !save( memory, NULL ) )
   {
      free( links );
      memory->nextId--;
      freeTexts( &memory->items[ --memory->count ] );
      return 0;
   }
   setLinks( memory, links, linkCount );
   return item.id;
}

uint64_t adg_remember( AdgMemory *memory, AdgKind kind, int positive, int64_t when, const char *source,
                       const char *subject, const char *relation, const char *object )
{
   if( !isFilled( object ) )
      return 0;
   return adg_remember_details( memory, kind, positive, when, source, subject, relation, object, NULL );
}

int adg_correct_details( AdgMemory *memory, uint64_t id, int positive, const char *subject, const char *relation,
                         const char *object, const AdgDetails *details )
{
   AdgExperience item  = describe( positive, subject, relation, object, details );
   AdgExperience *kept = findId( memory, id );
   Link *links         = NULL;
   AdgExperience old, changed;
   size_t linkCount;

   if( kept == NULL )
      return 0;
   old           = *kept;
   item.id       = old.id;
   item.when     = old.when;
   item.kind     = old.kind;
   item.source   = old.source;
   item.chat     = old.chat;
   item.recalled = old.recalled;
   item.used     = old.used;
   item.asked    = old.asked;
   item.askedAt  = old.askedAt;
   if( !isValid( &item ) || !copyItem( &changed, &item ) )
      return 0;

   *kept = changed;
   if( !makeLinks( memory, NULL, &links, &linkCount ) || !save( memory, NULL ) )
   {
      free( links );
      freeTexts( &changed );
      *kept = old;
      return 0;
   }
   setLinks( memory, links, linkCount );
   freeTexts( &old );
   return 1;
}

int adg_correct( AdgMemory *memory, uint64_t id, int positive, const char *subject, const char *relation,
                 const char *object )
{
   const AdgExperience *item = findId( memory, id );
   AdgDetails details;

   if( item == NULL || !isFilled( object ) )
      return 0;
   details = ( AdgDetails ){ item->from, item->until, item->with, item->chat };
   return adg_correct_details( memory, id, positive, subject, relation, object, &details );
}

int adg_forget( AdgMemory *memory, uint64_t id )
{
   AdgExperience *item = findId( memory, id );
   Link *links         = NULL;
   size_t linkCount, after;

   if( item == NULL || !makeLinks( memory, item, &links, &linkCount ) || !save( memory, item ) )
   {
      free( links );
      return 0;
   }

   setLinks( memory, links, linkCount );
   freeTexts( item );
   after = memory->count - ( size_t )( item - memory->items ) - 1;
   memmove( item, item + 1, after * sizeof( *item ) );
   memory->count--;
   return 1;
}

const AdgExperience *adg_find_between( const AdgMemory *memory, const AdgExperience *previous, int64_t from, int64_t to,
                                       const char *subject, const char *relation, const char *object )
{
   size_t i = previous != NULL ? ( size_t )( previous - memory->items ) + 1 : 0;

   for( ; i < memory->count; ++i )
      if( matches( memory, &memory->items[ i ], from, to, subject, relation, object ) )
         return &memory->items[ i ];
   return NULL;
}

int adg_same( const AdgMemory *memory, const char *first, const char *second )
{
   return isSameWord( memory, first, second );
}

int adg_alike( const char *first, const char *second )
{
   size_t distance;

   return areSimilar( first, second, &distance );
}

const AdgExperience *adg_similar( const AdgMemory *memory, const char *subject, const char *relation,
                                  const char *object, const char **word, const char **other )
{
   const AdgExperience *best = NULL;
   size_t least              = 0;

   for( size_t i = 0; i < memory->count; ++i )
   {
      const AdgExperience *item = &memory->items[ i ];
      int sameSubject           = isSameWord( memory, item->subject, subject );
      int sameObject            = isSameWord( memory, item->object, object );
      const char *asked         = sameSubject ? object : subject;
      const char *known         = sameSubject ? item->object : item->subject;
      size_t distance           = 0;

      if( joinsWords( item ) || sameSubject == sameObject || !isSameWord( memory, item->relation, relation ) ||
          !areSimilar( asked, known, &distance ) || ( best != NULL && distance >= least ) ||
          adg_find( memory, NULL, asked, ADG_SAME, known ) != NULL )
         continue;
      best   = item;
      least  = distance;
      *word  = asked;
      *other = known;
   }
   return best;
}

const AdgExperience *adg_find( const AdgMemory *memory, const AdgExperience *previous, const char *subject,
                               const char *relation, const char *object )
{
   return adg_find_between( memory, previous, INT64_MIN, INT64_MAX, subject, relation, object );
}

/* The events of one statement and its state are taken together here, as what was last is asked about. */
AdgFact adg_ask_at( const AdgMemory *memory, int64_t when, const char *subject, const char *relation,
                    const char *object )
{
   const AdgExperience *item = NULL;
   Count count               = { 0 };
   size_t size               = 0;
   int dated                 = 0;
   AdgFact fact;
   Key *keys;

   if( subject == NULL || relation == NULL || object == NULL )
      return factOf( &count );
   while( ( item = adg_find_between( memory, item, INT64_MIN, when, subject, relation, object ) ) != NULL )
   {
      countItem( &count, item );
      dated = dated || isDated( item );
      size++;
   }
   keys = dated ? malloc( size * sizeof( *keys ) ) : NULL;
   if( keys == NULL )
      return factOf( &count );

   size = 0;
   while( ( item = adg_find_between( memory, item, INT64_MIN, when, subject, relation, object ) ) != NULL )
      keys[ size++ ] = keyOf( memory, item );
   fact = judge( keys, size, dayFor( when ) );
   free( keys );
   return fact;
}

AdgFact adg_ask( const AdgMemory *memory, const char *subject, const char *relation, const char *object )
{
   return adg_ask_at( memory, INT64_MAX, subject, relation, object );
}

/* When the time of an event is not NULL, only the experiences with this time are taken. */
static int isRecalled( const AdgMemory *memory, const AdgExperience *item, int64_t until, const AdgExperience *one,
                       const char *event )
{
   return matches( memory, item, INT64_MIN, until, one->subject, one->relation, one->object ) &&
          ( event == NULL || strcmp( eventOf( item ), event ) == 0 );
}

/* The new state is written first, and the memory is changed only when it has been saved. */
static int recall( AdgMemory *memory, int64_t now, int64_t until, const AdgExperience *one, const char *event )
{
   size_t found = 0;
   char *temporary;
   FILE *file;

   for( size_t i = 0; i < memory->count; ++i )
      found += isRecalled( memory, &memory->items[ i ], until, one, event );
   if( found == 0 )
      return 1;
   file = memory->usedLost ? NULL : adg_temp_open( memory->usedPath, &temporary );
   if( file == NULL )
      return 0;

   fputs( USED_HEADER "\n", file );
   for( size_t i = 0; i < memory->count; ++i )
   {
      const AdgExperience *item = &memory->items[ i ];
      int more                  = isRecalled( memory, item, until, one, event );

      if( more || item->recalled > 0 )
         fprintf( file, "%" PRIu64 "\t%" PRId64 "\t%" PRIu64 "\n", item->id, more ? now : item->used,
                  item->recalled + ( more ? 1 : 0 ) );
   }
   if( !adg_temp_close( file, memory->usedPath, temporary ) )
      return 0;

   for( size_t i = 0; i < memory->count; ++i )
      if( isRecalled( memory, &memory->items[ i ], until, one, event ) )
      {
         memory->items[ i ].recalled++;
         memory->items[ i ].used = now;
      }
   return 1;
}

int adg_recall( AdgMemory *memory, int64_t now, int64_t until, const char *subject, const char *relation,
                const char *object )
{
   AdgExperience one = describe( 1, subject, relation, object, NULL );

   return recall( memory, now, until, &one, NULL );
}

int adg_recall_statement( AdgMemory *memory, int64_t now, int64_t until, const AdgExperience *one )
{
   return recall( memory, now, until, one, eventOf( one ) );
}

/* As in adg_recall, the new state is written first. */
int adg_asked( AdgMemory *memory, int64_t now, uint64_t id, AdgReaction reaction )
{
   AdgExperience *about = findId( memory, id );
   char *temporary;
   FILE *file;
   uint64_t times;

   if( about == NULL || memory->askedLost )
      return 0;
   times = about->asked;
   if( reaction == ADG_NEVER )
      times = NEVER;
   else if( reaction == ADG_LATER )
      times -= times > 0;
   else
      times++;
   if( reaction == ADG_ASKED && about->askedAt != 0 &&
       adg_find_between( memory, NULL, about->askedAt + 1, INT64_MAX, about->subject, about->relation,
                         about->object ) != NULL )
      times = 1;

   file = adg_temp_open( memory->askedPath, &temporary );
   if( file == NULL )
      return 0;
   fputs( ASKED_HEADER "\n", file );
   for( size_t i = 0; i < memory->count; ++i )
   {
      const AdgExperience *item = &memory->items[ i ];

      if( item == about || item->askedAt != 0 )
         fprintf( file, "%" PRIu64 "\t%" PRId64 "\t%" PRIu64 "\n", item->id, item == about ? now : item->askedAt,
                  item == about ? times : item->asked );
   }
   if( !adg_temp_close( file, memory->askedPath, temporary ) )
      return 0;
   setNote( about, 1, now, times );
   return 1;
}

AdgStatement *adg_statements( const AdgMemory *memory, int64_t now, size_t *count )
{
   AdgStatement *list = listStatements( memory, adg_day_of( now ), count );

   for( size_t i = 0; i < *count; ++i )
      list[ i ].strength = strengthAt( &list[ i ], now );
   if( list != NULL )
      qsort( list, *count, sizeof( *list ), compareStatements );
   return list;
}

int adg_belongs( const AdgMemory *memory, const AdgExperience *item, const AdgExperience *one )
{
   return matches( memory, item, INT64_MIN, INT64_MAX, one->subject, one->relation, one->object ) &&
          strcmp( eventOf( item ), eventOf( one ) ) == 0;
}

AdgStatement adg_statement( const AdgMemory *memory, int64_t when, const AdgExperience *one )
{
   AdgStatement found = { 0 };
   size_t size        = 0;
   size_t count;
   Key *keys = sortKeys( memory, when, one->subject, one->relation, one->object, 1, &count );

   for( size_t i = 0; keys != NULL && i < count; ++i )
      if( adg_belongs( memory, keys[ i ].item, one ) )
         keys[ size++ ] = keys[ i ];
   if( size > 0 )
   {
      AdgFact fact = judge( keys, size, dayFor( when ) );

      found = joinItems( keys, size, &fact );
   }
   free( keys );
   return found;
}

static int isSameRelation( const char *relation )
{
   return relation != NULL && strcmp( relation, ADG_SAME ) == 0;
}

AdgStatement *adg_answers( const AdgMemory *memory, int64_t until, const char *subject, const char *relation,
                           const char *object, size_t *count )
{
   size_t keyCount;
   Key *keys          = sortKeys( memory, until, subject, relation, object, isSameRelation( relation ), &keyCount );
   AdgStatement *list = NULL;

   *count = 0;
   if( keys != NULL )
      list = joinKeys( keys, keyCount, dayFor( until ), count );
   if( list != NULL )
      qsort( list, *count, sizeof( *list ), compareAnswers );
   free( keys );
   return list;
}

AdgStatement *adg_answers_on( const AdgMemory *memory, int64_t first, int64_t last, const char *subject,
                              const char *relation, const char *object, size_t *count )
{
   size_t keyCount, size;
   Key *keys          = sortKeys( memory, INT64_MAX, subject, relation, object, isSameRelation( relation ), &keyCount );
   AdgStatement *list = keys != NULL ? malloc( ( keyCount + 1 ) * sizeof( *list ) ) : NULL;

   *count = 0;
   for( size_t i = 0; list != NULL && i < keyCount; i += size )
   {
      AdgFact fact;

      size = sizeOf( &keys[ i ], keyCount - i );
      if( judgeBetween( &keys[ i ], size, first, last, &fact ) )
         list[ ( *count )++ ] = joinItems( &keys[ i ], size, &fact );
   }
   if( list != NULL )
      qsort( list, *count, sizeof( *list ), compareAnswers );
   free( keys );
   return list;
}

AdgStatement *adg_search( const AdgMemory *memory, const char *const *words, size_t wordCount, size_t *count )
{
   size_t keyCount, all = 0;
   int64_t today       = dayFor( INT64_MAX );
   Key *keys           = sortKeys( memory, INT64_MAX, NULL, NULL, NULL, 0, &keyCount );
   Match *matches      = malloc( ( memory->count + 1 ) * sizeof( *matches ) );
   AdgStatement *found = malloc( ( memory->count + 1 ) * sizeof( *found ) );

   *count = 0;
   if( keys == NULL || matches == NULL || found == NULL )
   {
      free( keys );
      free( matches );
      free( found );
      return NULL;
   }
   for( size_t at = 0; at < keyCount; at += matches[ all++ ].statement.count )
   {
      size_t size  = sizeOf( &keys[ at ], keyCount - at );
      AdgFact fact = judge( &keys[ at ], size, today );

      matches[ all ].statement = joinItems( &keys[ at ], size, &fact );
      matches[ all ].points    = 0;
   }

   for( size_t i = 0; i < wordCount; ++i )
   {
      size_t at = 0, fitting = 0;

      for( size_t j = 0; j < all; at += matches[ j++ ].statement.count )
      {
         matches[ j ].fit = fitStatement( memory, words[ i ], &keys[ at ], matches[ j ].statement.count );
         fitting += matches[ j ].fit > 0;
      }
      for( size_t j = 0; j < all; ++j )
         if( matches[ j ].fit > 0 )
            matches[ j ].points += ( double )matches[ j ].fit / ( double )fitting;
   }

   qsort( matches, all, sizeof( *matches ), compareMatches );
   while( *count < all && matches[ *count ].points > 0 &&
          2 * matches[ *count ].points >= matches[ 0 ].points - 1e-9 )
   {
      found[ *count ] = matches[ *count ].statement;
      ( *count )++;
   }
   free( keys );
   free( matches );
   return found;
}

int adg_track( const AdgMemory *memory, AdgTrack tracks[ ADG_TRACKS ] )
{
   size_t keyCount, size;
   Key *keys = sortKeys( memory, INT64_MAX, NULL, NULL, NULL, 0, &keyCount );

   memset( tracks, 0, ADG_TRACKS * sizeof( *tracks ) );
   if( keys == NULL )
      return 0;
   for( size_t i = 0; i < keyCount; i += size )
   {
      Count count = { 0 };
      int dated;

      size  = sizeOf( &keys[ i ], keyCount - i );
      dated = isAnyDated( &keys[ i ], size );
      for( size_t j = 0; j < size; ++j )
      {
         const AdgExperience *item = keys[ i + j ].item;

         /* What is settled as so since a given day has changed then. */
         if( item->kind == ADG_DECIDED && ( !isDated( item ) || adg_is_event( item ) ) &&
             natureOf( memory, item ) != ADG_TO_DO )
         {
            AdgFact before  = dated && j > 0 ? judge( &keys[ i ], j, item->said ) : factOf( &count );
            size_t known    = before.assumed || before.reported ? 0 : before.confirmed + before.denied;
            AdgTrack *track = &tracks[ before.certainty == 100 ? 4 : known < 3 ? known : 3 ];

            if( ( before.answer == ADG_YES || before.answer == ADG_NO ) && !before.planned )
            {
               track->checked++;
               track->right += ( before.answer == ADG_YES ) == ( item->positive != 0 );
            }
         }
         countItem( &count, item );
      }
   }
   free( keys );
   return 1;
}

/*
 * The chance that so many days or more fall on one day of the week is counted from the binomial distribution. The terms
 * are only in proportion to each other, so they are made smaller before they grow too large.
 */
int adg_is_habit( size_t hits, size_t all )
{
   double term  = 1;
   double total = 0;
   double tail  = 0;

   if( hits == 0 || hits > all )
      return 0;
   for( size_t i = 0; i <= all; ++i )
   {
      total += term;
      tail  += i >= hits ? term : 0;
      term  *= ( double )( all - i ) / ( double )( i + 1 ) / 6;
      if( total > 1e100 )
      {
         total /= 1e100;
         tail  /= 1e100;
         term  /= 1e100;
      }
   }
   return 7 * tail * 20 <= total;
}

void adg_set_nature( AdgMemory *memory, AdgNature ( *natureOf )( const AdgMemory *memory, const AdgExperience *item ) )
{
   memory->natureOf = natureOf;
}

int adg_can_ask( const AdgStatement *one, int64_t now, int daily )
{
   int64_t today = startOfDay( now );

   if( !daily )
      return !isRefused( one ) && ( one->askedAt == 0 || one->askedAt < today );
   return one->saved < today && !isPaused( one, now, today );
}

const AdgExperience *adg_question( const AdgMemory *memory, int64_t now, int daily )
{
   size_t count;
   AdgStatement *list         = listStatements( memory, adg_day_of( now ), &count );
   const AdgStatement *best   = NULL;
   const AdgExperience *first = NULL;
   int64_t today              = startOfDay( now );

   for( size_t i = 0; i < count; ++i )
   {
      const AdgStatement *one = &list[ i ];

      if( one->fact.certainty == 100 || joinsWords( one->first ) ||
          !isWorthAsking( memory, one, adg_day_of( now ) ) || isRefused( one ) || ( daily && !isForDay( one, now ) ) )
         continue;
      if( ( best == NULL || comesBefore( one, best, today ) ) && !adg_secret( memory, one->first->subject ) &&
          !adg_secret( memory, one->first->object ) )
         best = one;
   }
   if( best != NULL )
      first = best->first;
   free( list );
   return first;
}

const AdgExperience *adg_draw( const AdgMemory *memory, int64_t now )
{
   size_t count, left = 0;
   int64_t day                = adg_day_of( now );
   AdgStatement *list         = listStatements( memory, day, &count );
   const AdgExperience *first = NULL;

   for( size_t i = 0; i < count; ++i )
   {
      const AdgStatement *one = &list[ i ];

      if( !joinsWords( one->first ) && isWorthAsking( memory, one, day ) && isForDay( one, now ) &&
          ( one->fact.certainty < 100 || one->saved < now - MONTH ) )
         list[ left++ ] = *one;
   }
   for( size_t i = 0; i < left && first == NULL; ++i )
   {
      const AdgExperience *item = list[ ( mixDay( day ) % left + i ) % left ].first;

      if( !adg_secret( memory, item->subject ) && !adg_secret( memory, item->object ) )
         first = item;
   }
   free( list );
   return first;
}

int adg_day( const char *text, int64_t *from, int64_t *to )
{
   struct tm day = { 0 };
   struct tm first, next;
   time_t start, end;

   for( int i = 0; i < 10; ++i )
      if( i == 4 || i == 7 ? text[ i ] != '-' : text[ i ] < '0' || text[ i ] > '9' )
         return 0;
   if( text[ 10 ] != '\0' )
      return 0;

   day.tm_year  = atoi( text ) - 1900;
   day.tm_mon   = atoi( text + 5 ) - 1;
   day.tm_mday  = atoi( text + 8 );
   day.tm_isdst = -1;
   first        = day;
   next         = day;
   next.tm_mday++;
   start = mktime( &first );
   end   = mktime( &next );

   /* A day such as February 30 is moved by mktime to another month. */
   if( start == ( time_t )-1 || end == ( time_t )-1 || first.tm_mon != day.tm_mon || first.tm_mday != day.tm_mday )
      return 0;
   *from = ( int64_t )start;
   *to   = ( int64_t )end - 1;
   return 1;
}
