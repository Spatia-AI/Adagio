/*
 * Copyright (c) 2024-2026 Spatia-AI
 * https://github.com/Spatia-AI/Adagio
 *
 * Program...: Adagio
 * File......: adg-mem.c
 *
 * The memory is operated from the console.
 */

#include "adagio.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

static int usage( void )
{
   puts( "Usage: adg-mem <memory file> <command>\n"
         "\n"
         "  remember yes|no <who> <relation> <what> [time]       saves an experience\n"
         "  ask <who> <relation> [what]                          gives the answer and its sources\n"
         "  day <time> <who> <relation> [what]                   tells how it was at that time\n"
         "  known <day> <who> <relation> [what]                  tells what was known on that day\n"
         "  question                                             asks about the least certain answer\n"
         "  settle yes|no <who> <relation> <what> [time]         settles a contradiction\n"
         "  correct <no.> yes|no <who> <relation> <what> [time]  corrects a record\n"
         "  forget <no.>                                         deletes a record\n"
         "  list                                                 lists what is known, the most important first\n"
         "  show [from day] [to day]                             lists the records\n"
         "\n"
         "A day is written as 2026-12-31. A time can be also 2026-W53, 2026-12 or 2026. Behind a statement it is\n"
         "written as from=<time> and until=<time>. Both with the same time mean that it happened once. The person\n"
         "with whom it was is written as with=<who>." );
   return 2;
}

static int parseYesNo( const char *text, int *positive )
{
   *positive = strcmp( text, "yes" ) == 0;
   return *positive || strcmp( text, "no" ) == 0;
}

static int parseId( const char *text, uint64_t *id )
{
   char *end;

   if( text[ 0 ] < '0' || text[ 0 ] > '9' )
      return 0;
   *id = strtoull( text, &end, 10 );
   return *end == '\0';
}

static void printTime( int64_t when )
{
   char text[ 32 ]  = "?";
   time_t seconds   = ( time_t )when;
   struct tm *local = localtime( &seconds );

   if( local != NULL )
      strftime( text, sizeof( text ), "%Y-%m-%d %H:%M", local );
   printf( "%s", text );
}

/* The number of uses and the time of the last one. */
static void printUses( uint64_t recalled, int64_t used )
{
   if( recalled == 0 )
      return;
   printf( " (recalled: %" PRIu64 ", last ", recalled );
   printTime( used );
   printf( ")" );
}

/* The words, the person and the time. */
static void printWords( const AdgExperience *item, int positive )
{
   printf( "%s %s%s", item->subject, positive ? "" : "not ", item->relation );
   if( *item->object != '\0' )
      printf( " %s", item->object );
   if( *item->with != '\0' )
      printf( " %s", item->with );
   if( adg_is_event( item ) )
      printf( " %s", item->from );
   else
      printf( "%s%s%s%s", *item->from != '\0' ? " from " : "", item->from, *item->until != '\0' ? " until " : "",
              item->until );
}

static void printItem( const AdgExperience *item )
{
   printf( "  no. %" PRIu64 ", ", item->id );
   printTime( item->when );
   printf( ", %s%s: ", strcmp( item->source, ADG_USER ) == 0 ? "user" : item->source,
           item->kind == ADG_DECIDED   ? " (settled)"
           : item->kind == ADG_ASSUMED ? " (assumption)"
                                       : "" );
   printWords( item, item->positive );
   printUses( item->recalled, item->used );
   printf( "\n" );
}

/* The latest experience that agrees with the answer. Only what was known at the given time is counted. */
static const AdgExperience *latestOf( const AdgMemory *memory, int64_t when, const AdgStatement *one )
{
   const AdgExperience *first = one->first;
   const AdgExperience *last  = first;
   const AdgExperience *item  = NULL;

   while( ( item = adg_find_between( memory, item, INT64_MIN, when, first->subject, first->relation,
                                     first->object ) ) != NULL )
      if( adg_belongs( memory, item, first ) && item->positive == ( one->fact.answer != ADG_NO ) )
         last = item;
   return last;
}

/*
 * The answer itself and the number of its confirmations, without the experiences it comes from. It is not given in
 * percent, because that would look like the chance of being right.
 */
static void printAnswer( const AdgMemory *memory, int64_t when, const AdgStatement *one )
{
   const AdgFact *fact       = &one->fact;
   const AdgExperience *item = latestOf( memory, when, one );
   size_t against            = fact->answer == ADG_YES ? fact->othersNo : fact->othersYes;

   if( fact->answer == ADG_CONFLICT )
   {
      printf( "Contradiction: " );
      printWords( item, 1 );
      printf( "? For: %zu, against: %zu.", fact->confirmed, fact->denied );
   }
   else
   {
      printf( "%s: ", fact->answer == ADG_NO ? "No" : fact->planned ? "Planned" :
                      fact->ended ? "Not any more" : "Yes" );
      printWords( item, fact->answer == ADG_YES );
      printf( "." );
   }
   if( fact->assumed )
      printf( " This is only my assumption." );
   else if( fact->reported )
      printf( " I know it only from other people." );
   else if( fact->certainty > 0 )
      printf( " Confirmations: %zu%s.", fact->confirmed + fact->denied, fact->certainty == 100 ? " (settled)" : "" );
   if( !fact->reported && fact->answer != ADG_CONFLICT && against > 0 )
      printf( " Others say otherwise: %zu.", against );
}

/* The experiences are those known at the time when. */
static void printFact( const AdgMemory *memory, int64_t when, const AdgStatement *one )
{
   const AdgExperience *first = one->first;
   const AdgExperience *item  = NULL;

   printAnswer( memory, when, one );
   if( one->fact.answer == ADG_CONFLICT && when == INT64_MAX )
      printf( " What is true now?" );
   puts( "\n How I know:" );
   while( ( item = adg_find_between( memory, item, INT64_MIN, when, first->subject, first->relation,
                                     first->object ) ) != NULL )
      if( adg_belongs( memory, item, first ) )
         printItem( item );
}

/* The experiences used in an answer are noted. */
static void note( AdgMemory *memory, int64_t when, const char *subject, const char *relation, const char *object )
{
   if( !adg_recall( memory, ( int64_t )time( NULL ), when, subject, relation, object ) )
      fprintf( stderr, "The recalls were not saved.\n" );
}

/*
 * One answer is printed for each statement, the confirmed ones first. The object can be NULL. When the days are
 * given, it is told how it was then, and otherwise what was known at the time when.
 */
static void answer( AdgMemory *memory, int64_t when, const int64_t *days, const char *subject, const char *relation,
                    const char *object )
{
   size_t count;
   AdgStatement *all = days != NULL ? adg_answers_on( memory, days[ 0 ], days[ 1 ], subject, relation, object, &count )
                                    : adg_answers( memory, when, subject, relation, object, &count );

   if( all == NULL )
   {
      fprintf( stderr, "No memory is left on this computer.\n" );
      return;
   }
   for( size_t i = 0; i < count; ++i )
      printFact( memory, when, &all[ i ] );
   if( count == 0 )
      printf( "I don't know: %s %s %s?\n", subject, relation, object != NULL ? object : "what" );
   else
      note( memory, when, subject, relation, object );
   free( all );
}

/* What the memory says is printed only when it contradicts itself, so that the reply does not depend on it. */
static void question( AdgMemory *memory )
{
   const AdgExperience *item = adg_question( memory, ( int64_t )time( NULL ), 0 );
   AdgStatement one;

   if( item == NULL )
   {
      puts( "There is nothing to ask about." );
      return;
   }
   one = adg_statement( memory, INT64_MAX, item );
   printf( "Question: " );
   printWords( item, 1 );
   printf( "? It is answered with the command settle.\n" );
   if( one.fact.answer == ADG_CONFLICT )
      printFact( memory, INT64_MAX, &one );
   if( !adg_asked( memory, ( int64_t )time( NULL ), item->id, ADG_ASKED ) )
      fprintf( stderr, "The question was not noted.\n" );
}

/* How often the memory was right, counted from what was settled. */
static void printTracks( const AdgMemory *memory )
{
   static const char *names[ ADG_TRACKS ] = { "assumptions and other people", "one record", "two records",
                                              "three records or more", "settled before" };
   AdgTrack tracks[ ADG_TRACKS ];
   int begun = 0;

   if( !adg_track( memory, tracks ) )
      return;
   for( int i = 1; i <= ADG_TRACKS; ++i )
   {
      const AdgTrack *one = &tracks[ i % ADG_TRACKS ];

      if( one->checked == 0 )
         continue;
      if( !begun )
         puts( "How often the memory was right when it was checked:" );
      begun = 1;
      printf( "  %s: %zu of %zu\n", names[ i % ADG_TRACKS ], one->right, one->checked );
   }
}

/* Every statement is listed once, the most important first. No use is noted for looking through them. */
static void list( const AdgMemory *memory )
{
   size_t count;
   AdgStatement *all = adg_statements( memory, ( int64_t )time( NULL ), &count );

   if( all == NULL )
   {
      fprintf( stderr, "No memory is left on this computer.\n" );
      return;
   }
   printf( "Statements: %zu\n", count );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgStatement *one = &all[ i ];

      printf( "  " );
      printAnswer( memory, INT64_MAX, one );
      printf( " Strength: %.1f. Records: %zu", one->strength, one->count );
      if( one->outdated > 0 )
         printf( " (outdated: %zu)", one->outdated );
      printf( ", last " );
      printTime( one->saved );
      printUses( one->recalled, one->used );
      printf( "\n" );
   }
   free( all );
   printTracks( memory );
}

/* The time and the person are taken from the end of the command. The number of the parts left is returned. */
static int takeDetails( char **rest, int count, AdgDetails *details )
{
   while( count > 0 )
   {
      const char *last = rest[ count - 1 ];

      if( strncmp( last, "from=", 5 ) == 0 )
         details->from = last + 5;
      else if( strncmp( last, "until=", 6 ) == 0 )
         details->until = last + 6;
      else if( strncmp( last, "with=", 5 ) == 0 )
         details->with = last + 5;
      else
         break;
      --count;
   }
   return count;
}

static int run( int argc, char **argv )
{
   AdgMemory *memory;
   const char *command;
   char **rest;
   int count, positive = 0, status = 0;
   size_t badLine;
   uint64_t id        = 0;
   AdgDetails details = { NULL, NULL, NULL, NULL };
   int64_t from = INT64_MIN, to = INT64_MAX, ignored, days[ 2 ];

   if( argc < 3 )
      return usage();
   command = argv[ 2 ];
   rest    = argv + 3;
   count   = argc - 3;
   if( strcmp( command, "remember" ) == 0 || strcmp( command, "settle" ) == 0 || strcmp( command, "correct" ) == 0 )
      count = takeDetails( rest, count, &details );

   memory = adg_open( argv[ 1 ], &badLine );
   if( memory == NULL )
   {
      if( badLine == ADG_BAD_VERSION )
         fprintf( stderr, "The memory file is from a newer version of the program. Nothing has been changed in it.\n" );
      else if( badLine > 0 )
         fprintf( stderr, "The memory file is damaged in line %zu. Nothing has been changed in it.\n", badLine );
      else
         fprintf( stderr, "The memory file cannot be opened.\n" );
      return 1;
   }

   if( ( strcmp( command, "remember" ) == 0 || strcmp( command, "settle" ) == 0 ) && count == 4 &&
       parseYesNo( rest[ 0 ], &positive ) )
   {
      AdgKind kind = strcmp( command, "settle" ) == 0 ? ADG_DECIDED : ADG_HEARD;

      id = adg_remember_details( memory, kind, positive, ( int64_t )time( NULL ), ADG_USER, rest[ 1 ], rest[ 2 ],
                                 rest[ 3 ], &details );
      if( id == 0 )
         status = 1;
      else
      {
         const AdgExperience *saved = NULL;
         AdgStatement one;

         printf( "Saved as no. %" PRIu64 ".\n", id );
         do
            saved = adg_find( memory, saved, rest[ 1 ], rest[ 2 ], rest[ 3 ] );
         while( saved->id != id );
         one = adg_statement( memory, INT64_MAX, saved );
         if( one.fact.answer == ADG_CONFLICT )
            printFact( memory, INT64_MAX, &one );
      }
   }
   else if( strcmp( command, "ask" ) == 0 && ( count == 2 || count == 3 ) )
      answer( memory, INT64_MAX, NULL, rest[ 0 ], rest[ 1 ], count == 3 ? rest[ 2 ] : NULL );
   else if( strcmp( command, "day" ) == 0 && ( count == 3 || count == 4 ) &&
            adg_days( rest[ 0 ], &days[ 0 ], &days[ 1 ] ) )
   {
      printf( "%s:\n", rest[ 0 ] );
      answer( memory, INT64_MAX, days, rest[ 1 ], rest[ 2 ], count == 4 ? rest[ 3 ] : NULL );
   }
   else if( strcmp( command, "known" ) == 0 && ( count == 3 || count == 4 ) && adg_day( rest[ 0 ], &from, &to ) )
   {
      printf( "Known on %s:\n", rest[ 0 ] );
      answer( memory, to, NULL, rest[ 1 ], rest[ 2 ], count == 4 ? rest[ 3 ] : NULL );
   }
   else if( strcmp( command, "question" ) == 0 && count == 0 )
      question( memory );
   else if( strcmp( command, "list" ) == 0 && count == 0 )
      list( memory );
   else if( strcmp( command, "correct" ) == 0 && count == 5 && parseId( rest[ 0 ], &id ) &&
            parseYesNo( rest[ 1 ], &positive ) )
   {
      status = adg_correct_details( memory, id, positive, rest[ 2 ], rest[ 3 ], rest[ 4 ], &details ) ? 0 : 1;
      if( status == 0 )
         printf( "Corrected: no. %" PRIu64 ".\n", id );
   }
   else if( strcmp( command, "forget" ) == 0 && count == 1 && parseId( rest[ 0 ], &id ) )
   {
      status = adg_forget( memory, id ) ? 0 : 1;
      if( status == 0 )
         printf( "Deleted: no. %" PRIu64 ".\n", id );
   }
   else if( strcmp( command, "show" ) == 0 && count <= 2 && ( count < 1 || adg_day( rest[ 0 ], &from, &ignored ) ) &&
            ( count < 2 || adg_day( rest[ 1 ], &ignored, &to ) ) )
   {
      const AdgExperience *item = NULL;

      while( ( item = adg_find_between( memory, item, from, to, NULL, NULL, NULL ) ) != NULL )
         printItem( item );
   }
   else
      status = usage();

   if( status == 1 )
      fprintf( stderr, "Failed: there is no such number or time, a part is empty or the file cannot be saved.\n" );
   adg_close( memory );
   return status;
}

#ifdef _WIN32

/* On Windows arguments are passed in an old code page, so they are read as UTF-16 to keep Polish letters. */
int main( void )
{
   int argc = 0, i, status = 1;
   wchar_t **wide = CommandLineToArgvW( GetCommandLineW(), &argc );
   char **argv    = wide != NULL ? calloc( ( size_t )argc + 1, sizeof( *argv ) ) : NULL;
   UINT oldPage   = GetConsoleOutputCP();

   if( argv == NULL )
      return 1;
   for( i = 0; i < argc; ++i )
   {
      int size = WideCharToMultiByte( CP_UTF8, 0, wide[ i ], -1, NULL, 0, NULL, NULL );

      argv[ i ] = size > 0 ? malloc( ( size_t )size ) : NULL;
      if( argv[ i ] == NULL )
         break;
      WideCharToMultiByte( CP_UTF8, 0, wide[ i ], -1, argv[ i ], size, NULL, NULL );
   }

   if( i == argc )
   {
      SetConsoleOutputCP( CP_UTF8 );
      status = run( argc, argv );
      fflush( stdout );
      if( oldPage != 0 )
         SetConsoleOutputCP( oldPage );
   }

   while( i-- > 0 )
      free( argv[ i ] );
   free( argv );
   LocalFree( wide );
   return status;
}

#else

int main( int argc, char **argv )
{
   return run( argc, argv );
}

#endif
