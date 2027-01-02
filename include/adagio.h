/*
 * Copyright (c) 2024-2026 Spatia-AI
 * https://github.com/Spatia-AI/Adagio
 *
 * Library...: Adagio
 * File......: adagio.h
 *
 */

#ifndef ADAGIO_H
#define ADAGIO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>


#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define IIF( condition, trueValue, falseValue ) ( ( condition ) ? ( trueValue ) : ( falseValue ) )

/*
 * An experience is what happened, when, and how it is known. Facts are not stored,
 * they are counted from experiences. Text is kept in UTF-8 as it was written. Small and
 * capital letters are not told apart when it is compared.
 */

/*
 * Two forms of one word, such as "kawy" and "kawę", are joined by an experience with this
 * relation. They are then taken for the same word in every subject, relation and object.
 * It is an experience like any other, so it can be denied, settled, corrected and forgotten.
 */
#define ADG_SAME "="

/*
 * The source of everything said by the user. An answer is counted from the words of the user
 * and from settled experiences. What other people have said is counted apart: it gives an
 * answer only when the user has said nothing, and it never changes the answer of the user.
 */
#define ADG_USER "użytkownik"

typedef enum
{
   ADG_HEARD   = 1, /* heard from outside */
   ADG_ASSUMED = 2, /* assumed; never counted against what was heard */
   ADG_DECIDED = 3  /* settled; earlier experiences are no longer counted */
} AdgKind;

typedef enum
{
   ADG_UNKNOWN = 0,
   ADG_YES,
   ADG_NO,
   ADG_CONFLICT /* both confirmed and denied; a decision is needed */
} AdgAnswer;

typedef struct
{
   uint64_t id;       /* never reused, even after the experience is forgotten */
   int64_t  when;     /* seconds since 1970-01-01 UTC */
   AdgKind  kind;
   int      positive; /* 1 when the statement is confirmed, 0 when it is denied */
   char     *source;  /* where the statement comes from */
   char     *subject;
   char     *relation;
   char     *object;  /* an empty text when there is none, as in "it rained" */
   char     *from;    /* when it was so, see AdgDetails; these four are empty when they are not known */
   char     *until;
   char     *with;
   char     *chat;
   int64_t  said;     /* the day on which it was saved, see adg_day_of */
   int64_t  begins;   /* the first and the last day on which it was so, INT64_MIN and INT64_MAX when not known; */
   int64_t  ends;     /* without from and until it is so from the day on which it was said */
   uint64_t recalled; /* number of answers in which the experience was used */
   int64_t  used;     /* time of the last use; 0 when there was none */
   uint64_t asked;    /* number of questions asked about it that were left without an answer */
   int64_t  askedAt;  /* time of the last one; 0 when there was none */
} AdgExperience;

/*
 * What is known about an experience apart from who and what. Each of these texts can be NULL.
 *
 * The time when it was so is not the time when it was said. It is written as 2019-05-17, and
 * when the day is not known, only as a week, 2019-W20, a month, 2019-05, or a year, 2019.
 * What happened at one time is an event, and its from and until are the same. What has only
 * from still lasts, and what has only until has ended then.
 */
typedef struct
{
   const char *from;
   const char *until;
   const char *with; /* with whom it was, in the words in which it was said */
   const char *chat; /* the chat in which it was said */
} AdgDetails;

/*
 * The certainty is given in percent: 100 * n / ( n + 1 ) for n agreeing experiences, which
 * is the confidence used in NARS, and 100 for a settled answer. It says how much was heard,
 * and it is not the chance of being right, see adg_track. So it only puts the answers in order,
 * and the user is told the number n itself. It is 0 when there is no answer, when the experiences
 * contradict each other and when the answer is only assumed, reported or planned.
 *
 * Two experiences contradict each other only when they are about the same time. What was said
 * with its beginning, as "since 2025 she does not live there", ends the opposite that was so
 * before, and it is not a contradiction. When other people say it, only their own words are
 * ended. What was said before its first day is a plan. It becomes a fact only when it is said
 * again on that day or later.
 */
typedef struct
{
   AdgAnswer answer;
   size_t    confirmed; /* number of experiences in favour */
   size_t    denied;    /* number of experiences against */
   int       assumed;   /* 1 when the answer is based on assumptions only */
   int       reported;  /* 1 when the answer is based only on the words of other people */
   size_t    othersYes; /* number of experiences from other people in favour */
   size_t    othersNo;  /* number of experiences from other people against */
   int       certainty;
   int       planned;   /* 1 when the answer is only a plan */
   int64_t   due;       /* the last day of the time planned; 0 when it is not a plan */
   int       ended;     /* 1 when it was so and has ended before today */
} AdgFact;

/*
 * One statement with all its experiences joined. An event is a statement apart for every time
 * at which it happened. Nothing is joined in the memory itself, so the date and the source of
 * every experience are kept.
 */
typedef struct
{
   const AdgExperience *first; /* the first experience of the statement */
   AdgFact   fact;
   size_t    count;            /* number of all its experiences */
   size_t    outdated;         /* number of those no longer counted in the answer */
   uint64_t  recalled;         /* number of answers in which it was used */
   int64_t   saved;            /* time of the latest experience */
   int64_t   used;             /* time of the last use; 0 when there was none */
   uint64_t  asked;            /* number of questions about it that were left without an answer */
   int64_t   askedAt;          /* time of the last one; 0 when there was none */
   double    strength;         /* how strong it is now; it fades when the statement is not used */
} AdgStatement;

typedef struct AdgMemory AdgMemory;

/* Stored in badLine when the file is not damaged, but its format is newer than this library. */
#define ADG_BAD_VERSION SIZE_MAX

/*
 * The memory is opened from a text file; a missing file is taken as an empty memory.
 * NULL is returned on error. A damaged line is never skipped silently: its number
 * is stored in badLine (ADG_BAD_VERSION for a newer format, 0 for any other error).
 * badLine may be NULL.
 *
 * A file in the format 1, without the details, is opened too, and it stays in this format until
 * a detail has to be saved. Then it is changed to the format 2, and a copy of the old file is
 * left in <path>.1 for an older program. What is forgotten later is still in this copy.
 */
AdgMemory *adg_open( const char *path, size_t *badLine );
void adg_close( AdgMemory *memory );

/*
 * Every change is saved at once. If saving fails, the memory is left unchanged. It fails also
 * when the file was changed by another program after it was opened, and then the memory has to
 * be opened again.
 */

/* The id of the new experience is returned, or 0 on error. */
uint64_t adg_remember( AdgMemory *memory, AdgKind kind, int positive, int64_t when, const char *source,
                       const char *subject, const char *relation, const char *object );

/* The same with the details, which can be NULL. 0 is returned also when there is no such time. */
uint64_t adg_remember_details( AdgMemory *memory, AdgKind kind, int positive, int64_t when, const char *source,
                               const char *subject, const char *relation, const char *object,
                               const AdgDetails *details );

/* 1 is returned on success, 0 when the id is not found or saving fails. The details are left as they are. */
int adg_correct( AdgMemory *memory, uint64_t id, int positive, const char *subject, const char *relation,
                 const char *object );
int adg_forget( AdgMemory *memory, uint64_t id );

/* The same with the time and the person corrected. The chat is left as it is. */
int adg_correct_details( AdgMemory *memory, uint64_t id, int positive, const char *subject, const char *relation,
                         const char *object, const AdgDetails *details );

/*
 * The current state of one statement is returned. When nothing is known about today, the answer
 * is about the last time before it, and then about the first one after it.
 */
AdgFact adg_ask( const AdgMemory *memory, const char *subject, const char *relation, const char *object );

/*
 * What was known at the given time is returned: later experiences are not counted. Corrected
 * experiences are counted as they are now, and forgotten ones are not counted. How it was on a
 * given day is told by adg_answers_on.
 */
AdgFact adg_ask_at( const AdgMemory *memory, int64_t when, const char *subject, const char *relation,
                    const char *object );

/*
 * Matching experiences are returned one by one, oldest first. The search is started
 * with previous = NULL. Any text is matched by NULL. The result is valid until the
 * next change.
 */
const AdgExperience *adg_find( const AdgMemory *memory, const AdgExperience *previous,
                               const char *subject, const char *relation, const char *object );

/* The same search, limited to what was saved in the time from - to, with both ends included. */
const AdgExperience *adg_find_between( const AdgMemory *memory, const AdgExperience *previous,
                                       int64_t from, int64_t to, const char *subject, const char *relation,
                                       const char *object );

/*
 * The statement with the words and the time of one is returned, as it was known at the time
 * when. Only the texts of one are used, so it does not have to be in the memory. The first
 * experience is NULL when there is no such statement.
 */
AdgStatement adg_statement( const AdgMemory *memory, int64_t when, const AdgExperience *one );

/* 1 is returned when item is an experience of the statement with the words and the time of one. */
int adg_belongs( const AdgMemory *memory, const AdgExperience *item, const AdgExperience *one );

/* 1 is returned when it happened at one time, which can be a day, a week, a month or a year. */
int adg_is_event( const AdgExperience *item );

/*
 * Every statement with the given parts is listed once, as it was known at the time until.
 * Any text is matched by NULL. Confirmed statements come first, then contradictions, then
 * those that have ended, then denied ones. In each group the latest comes first, because what
 * was said last is the most likely to be true now. Joined words are left out, unless the
 * relation is ADG_SAME. The list is released in the same way as that of adg_statements.
 */
AdgStatement *adg_answers( const AdgMemory *memory, int64_t until, const char *subject, const char *relation,
                           const char *object, size_t *count );

/*
 * How it was from one day to another, according to everything known now. The days are counted as
 * in adg_days. When something has changed in this time, the answer is about its end. What was
 * said without any time is taken as true from the day on which it was said.
 */
AdgStatement *adg_answers_on( const AdgMemory *memory, int64_t first, int64_t last, const char *subject,
                              const char *relation, const char *object, size_t *count );

/*
 * The statements that share words with the given ones are listed, the best match first. A
 * word with another ending counts half, and a word found in many statements counts less.
 * Everything with less than half of the points of the best match is left out. It is only a
 * guess at what was meant. The list is released in the same way as that of adg_statements.
 */
AdgStatement *adg_search( const AdgMemory *memory, const char *const *words, size_t wordCount, size_t *count );

/* 1 is returned when both texts are the same word, also when they are two joined forms of it. */
int adg_same( const AdgMemory *memory, const char *first, const char *second );

/* 1 is returned when the texts differ in the ending of exactly one word, as "kawy" and "kawę" do. */
int adg_alike( const char *first, const char *second );

/* 1 is returned when a password is named in the text. It should stand on the screen only on request. */
int adg_secret( const AdgMemory *memory, const char *text );

/*
 * An experience is found that differs from the given statement only in the subject or only
 * in the object, and there only in the ending of one word. Any text is matched by NULL. The
 * two different parts are stored in word and other. Of several such experiences the one with
 * the shortest endings is chosen. NULL is returned when there is none, or when it is already
 * known whether the two parts are the same. The result is valid until the next change.
 */
const AdgExperience *adg_similar( const AdgMemory *memory, const char *subject, const char *relation,
                                  const char *object, const char **word, const char **other );

/* 0 is returned when the texts are equal, apart from small and capital letters, as in strcmp. */
int adg_compare_text( const char *first, const char *second );

/*
 * The matching experiences not later than until are noted as used in an answer at the
 * time now. Any text is matched by NULL. The uses are kept in a separate file, <path>.used,
 * so the memory file is not changed. 1 is returned on success. 0 is returned when the
 * uses cannot be saved, or when their file is damaged, and then nothing is changed.
 */
int adg_recall( AdgMemory *memory, int64_t now, int64_t until, const char *subject, const char *relation,
                const char *object );

/* The same for the experiences of one statement, see adg_statement. */
int adg_recall_statement( AdgMemory *memory, int64_t now, int64_t until, const AdgExperience *one );

/*
 * A question asked by the program about the statement of the experience is noted, or the
 * reaction to it. It is not a use: a matter does not become important because the program
 * has asked about it. The notes are kept in a separate file, <path>.asked. 1 is returned on
 * success. 0 is returned when the id is not found, when the notes cannot be saved, or when
 * their file is damaged, and then nothing is changed.
 */
typedef enum
{
   ADG_ASKED,  /* the question was shown */
   ADG_UNSURE, /* the user does not know; the next pause is twice as long */
   ADG_LATER,  /* the question was put off; it does not count as left without an answer */
   ADG_NEVER   /* it is not asked about any more, until something new is said about it */
} AdgReaction;

int adg_asked( AdgMemory *memory, int64_t now, uint64_t id, AdgReaction reaction );

/*
 * The memory is put in order as it is at the time now: every statement is listed once, with
 * contradictions first and the others from the strongest. The strength is the number of
 * experiences and uses, and half of it is lost in every 30 days without a new one, so what
 * is not used fades and moves down the list. The answer and the certainty do not fade.
 * Nothing is settled, changed or deleted. The number of statements is stored in count.
 * The list is released with free and is valid until the next change. NULL is returned when
 * no memory is left.
 */
AdgStatement *adg_statements( const AdgMemory *memory, int64_t now, size_t *count );

/*
 * 1 is returned when it is time to ask about the statement. When daily is 1, it was saved before
 * today, and the last question left without an answer was asked at least 7 days ago, then 14, 28
 * and so on up to 224 days. After a new experience it is 7 days again. On request, when daily is
 * 0, it is enough that it was not asked about today. Only asked, askedAt and saved are used.
 */
int adg_can_ask( const AdgStatement *one, int64_t now, int daily );

/*
 * The statement to be asked about is returned as its first experience, or NULL when there
 * is none. A contradiction comes first, then the least certain answer, and among equally
 * certain ones the one not saved, used or asked about for the longest time. A settled answer is
 * left out, and one used or asked about today comes last. Joined words are never asked about, nor
 * are passwords, because a question stands on the screen without being requested.
 *
 * A plan is asked about before anything else when its time has passed, and never earlier. A plan that was
 * called off is not asked about at all. What has happened once or has ended is not asked about, unless it is
 * doubtful.
 *
 * For the question of the day, when daily is 1, it is time to ask about it, see adg_can_ask, and it
 * was not used in the last 7 days. The result is valid until the next change.
 */
const AdgExperience *adg_question( const AdgMemory *memory, int64_t now, int daily );

/*
 * A statement is drawn from all those that could be the question of the day, and each of them has
 * the same chance. Also settled ones are drawn, when nothing was said about them for 30 days. The
 * least certain matters say nothing about how often the memory is right in the others, and what
 * has changed would never be found. On one day it is always the same statement, as long as the
 * memory does not change.
 */
const AdgExperience *adg_draw( const AdgMemory *memory, int64_t now );

/*
 * 1 is returned when the same matter falls on one day of the week so often that it is hardly a chance: on so many
 * days as in hits, from all the days on which it was done, or was expected and not done. By chance every day of
 * the week has the same share. All seven of them are looked through, so each one has to be seven times as unlikely
 * as 1 in 20. So 3 of 3 are enough, 4 of 4 to 6, 5 of 7 to 9, and 6 of 10 to 13.
 */
int adg_is_habit( size_t hits, size_t all );

/*
 * What only the words of an experience can tell. The library does not know the words, so the program can tell it
 * with adg_set_nature. What is over is asked about only when it is doubtful, like what has happened once. What
 * was to be done is not asked about when it is done, and it is not counted in adg_track, because the memory was
 * not wrong before. What is private is never asked about. Until natureOf is given everything is lasting.
 */
typedef enum
{
   ADG_LASTING, /* it is so until something else is said: Ala lubi kawę */
   ADG_OVER,    /* it cannot change any more: Ala kupiła rower */
   ADG_TO_DO,   /* it is open until it is done: Ala musi kupić chleb */
   ADG_PRIVATE  /* the user does not want to be asked about it */
} AdgNature;

void adg_set_nature( AdgMemory *memory, AdgNature ( *natureOf )( const AdgMemory *memory, const AdgExperience *item ) );

/*
 * How often the memory was right. Every settled experience is compared with the answer known
 * just before it. The cases are counted apart for answers known only from assumptions or from
 * other people, from one experience, from two, from more, and for those settled before. A
 * statement without an answer or with a contradiction is not counted, because nothing was claimed
 * then. Neither is a plan, nor something that has changed since a given day, because the memory
 * was not wrong then.
 */
#define ADG_TRACKS 5

typedef struct
{
   size_t checked;
   size_t right;
} AdgTrack;

/* 1 is returned on success, 0 when no memory is left. */
int adg_track( const AdgMemory *memory, AdgTrack tracks[ ADG_TRACKS ] );

/*
 * The first and the last second of a day in local time are found. The day is written as
 * 2026-12-31. 0 is returned when there is no such day, and then nothing is changed.
 */
int adg_day( const char *text, int64_t *from, int64_t *to );

/*
 * The first and the last day of a time written as in AdgDetails are found. The days are counted
 * from 1970-01-01, so they can be added and subtracted, and every eighth one is the same day of
 * the week. 0 is returned when there is no such time, and then nothing is changed.
 */
int adg_days( const char *text, int64_t *first, int64_t *last );

/* The day of a time in seconds, in local time. */
int64_t adg_day_of( int64_t when );

/* A day is written as 2026-12-31. Only the years 1 - 9999 can be written. */
#define ADG_DAY_BYTES 11

void adg_day_text( int64_t day, char text[ ADG_DAY_BYTES ] );

/*
 * Files. Paths are given in UTF-8 on every system.
 *
 * A file is saved in one step: a temporary file, <path>.new, is written first and then
 * takes the place of the old one, so the old one is not damaged by an interrupted save.
 * It is written by one program at a time, and another one waits for about a second.
 * 1 is returned by adg_temp_close when the file is saved. Otherwise, and when path is NULL,
 * the temporary file is removed and 0 is returned.
 */
FILE *adg_file_open( const char *path, const char *mode );
FILE *adg_temp_open( const char *path, char **temporary );
int adg_temp_close( FILE *file, const char *path, char *temporary );

#endif
