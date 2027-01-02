/*
 * Copyright (c) 2024-2026 Spatia-AI
 * https://github.com/Spatia-AI/Adagio
 *
 * Program...: Adagio
 * File......: adagio.c
 *
 */

/* The program uses the library lib/libadagio.a of this repository and the library
 * Spatia-desktop, and both have to be built first. The Makefile looks for
 * Spatia-desktop in the folder next to Adagio, and another place can be given
 * with make DESKTOP=path.
 *
 *    https://github.com/Spatia-AI/Spatia-desktop
 */

/* The answers come from the memory and not from a language model. A sentence is
 * kept as an experience in the file .adagio/memory.txt in the home folder. A
 * question is answered from the experiences, together with how the answer is
 * known. The same file can be used with the console program bin/adg-mem.
 *
 * The chats are kept in the folder .adagio/chats and the settings are kept next
 * to it in .adagio/settings.txt.
 *
 * Simple sentences are understood, see understand. The verb divides them, and a verb not
 * met before is asked about once. When two words look like two forms of one word, it is
 * asked whether they are the same, see askSame. When someone has moved to another place, it
 * is asked whether the earlier one is still true, see askEarlier.
 *
 * "Wczoraj", "w piątek" and "od 2020" are turned into dates, see takeTimes, so a sentence stays
 * true on another day. What is said about the future is a plan, and it is asked about when its
 * time has passed. The time when a sentence was saved is not shown in a chat, because it says
 * nothing about the matter itself. It is shown only when it is asked about.
 *
 * When there is no answer, something may follow from what is known: Reks is a dog and every dog likes
 * walks, see conclude. It is always shown what it follows from, and those for whom the rule is not true.
 * "Lekarz ma dyżur" can be about one doctor, so it is asked which one is meant before anything follows
 * from it, see askWhich. When the user says something else than what follows, it is asked whether the
 * rule is still true, see askRule. When nothing follows, the closest things are shown, see putNearest
 * and putFound. None of this is ever saved without the user.
 *
 * The program begins by itself at most twice a day, with one reminder and one question, and only
 * between 8 and 21. It never does it during a chat, and it brings up one matter at a time, see
 * begin. What it asks about is chosen in putNext, and the reason is always told. A question of
 * the user that had no answer is kept in .adagio/questions.txt and is asked back another day.
 * "Przypomnij mi jutro o lekarzu" is saved as a matter of that day, see turnReminder.
 *
 * The user can tell the program how to behave: "odpowiadaj krótko rano", "nie odzywaj się przed
 * 10" or "nie pytaj mnie o pracę". Such a wish is an experience like any other, so it is seen in
 * the memory and can be deleted there, and the last one decides, see turnManners and loadManners.
 *
 * A habit is the same matter on the same day of the week more often than by chance, see
 * findHabits. It is counted from the experiences each time and never saved. It is told only when
 * it is asked about, together with the numbers, and it stays a conclusion until the user confirms
 * it. All that is known about the user is gathered in the same way, see findProfile. It is shown
 * in a chat and on the page Profile in the settings, where each matter can be deleted.
 *
 * More questions are asked on request, see askMeWords. What is known is listed on request, see
 * knowWords, and so is what is not known, see openAsks.
 *
 * An answer gets a frame, green when it is confirmed by experiences and orange
 * when it is only an assumption, a conclusion or the words of other people, or when the
 * experiences contradict each other.
 */

#include "adagio.h"
#include "spatia-desktop.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <utime.h>

#if defined( _WIN32 )
   #include <windows.h>
   #include <direct.h>
   #define MAKE_FOLDER( path ) _mkdir( path )
#else
   #define MAKE_FOLDER( path ) mkdir( path, 0755 )
#endif

#define TITLE_BYTES  100
#define ID_BYTES     32
#define USER_BYTES   64
#define PATH_BYTES   1100
#define HEADER       "ADAGIO-CHAT 1\n"

/* The longest sentence that is understood has so many words. */
#define WORDS        24

/* So many statements are shown at most when there is no sure answer. */
#define EXAMPLES     3

/* So many statements that say what something is can lead to a rule: Reks, jamnik, pies, zwierzę. */
#define STEPS        3

/* The program begins by itself only from the first hour until the last one. */
#define FIRST_HOUR   8
#define LAST_HOUR    21

/* A chat with no new message for so many seconds is over. The window is in use when a key or the mouse was used so many
 * seconds ago. Every so many seconds it is looked whether there is something to say.
 */
#define SILENCE      ( 60 * 60 )
#define IN_USE       ( 2 * 60 )
#define LOOK_AROUND  60

/* After so many questions of the day the next one is drawn from all matters. */
#define BEFORE_DRAW  4

/* So many questions without an answer are kept, and each of them is asked back at most so many times. */
#define OPEN_ROOM    50
#define OPEN_TIMES   3
#define OPEN_HEADER  "adagio-questions\t1"

/* The mark of an answer is the color of its frame. A question has none. */
typedef struct
{
   xBool   user;
   WebMark mark;
   char   *text;
} Message;

/* A chat is a row of questions and answers in turn. It can begin with the question
 * of the day. The title is set only when the chat was renamed, otherwise it is NULL
 * and the first question is shown in its place.
 */
typedef struct
{
   char    *title;
   Message *items;
   int      count;
   int      room;
} Chat;

/* A text that is built piece by piece. */
typedef struct
{
   char  *data;
   size_t length;
   size_t room;
} Text;

/* One chat as it is shown in the list. */
typedef struct
{
   char   id[ ID_BYTES ];
   char   title[ TITLE_BYTES + 1 ];
   time_t time;
} Entry;

/* A word of a sentence. A part written in quotes is one word. */
typedef struct
{
   char *text;
   xBool quoted;
} Word;

typedef enum
{
   FORM_STATEMENT,
   FORM_QUESTION,
   FORM_RECORDS, /* the records saved in a given time */
   FORM_ABOUT,   /* everything about the subject */
   FORM_KNOWN,   /* everything that was known on a given day */
   FORM_WHEN,    /* when it was so */
   FORM_WITH,    /* with whom it was */
   FORM_DAY,     /* what happened in a given time */
   FORM_TASKS,   /* what has still to be done; only the verb can be given as the object */
   FORM_HABITS,  /* what comes back on the same day of the week */
   FORM_PROFILE  /* everything about the user */
} Form;

/* What a statement is waiting for. */
typedef enum
{
   WAIT_ANSWER, /* it was asked about, and it is settled by yes or no */
   WAIT_OFFER,  /* the same, but the answer was not asked for and can be left out */
   WAIT_DRAFT,  /* it is saved after yes, and nothing is saved after no */
   WAIT_WHICH   /* it is asked whether it is so for every one of a kind, see askWhich */
} Wait;

/* The longest "with whom" that is kept apart from the rest of a sentence. */
#define WITH_BYTES 96

/* A sentence turned into the parts of an experience. The parts lie in text. In a
 * question the part that is asked for is NULL. The word with which it was asked, such as
 * "gdzie", is in asks when it is known. The source is NULL when it is the user. An object
 * marked as whole is never divided into several ones. It is noted in changed that it was so
 * before: Ala już nie lubi kawy. It is noted in done that it was asked whether the matter is
 * done, so it is closed by "tak", or that it was asked when it has to be done. When slip is not
 * 0, it is the number of a record that is corrected, so no new one is made.
 *
 * The time it is about is in from and until, written as in the memory, and both are empty when
 * it was not said. In a question only the records from savedFrom to savedUntil are counted. When
 * "nie" is the answer to this sentence, it is not true from the day in since. In a question about habits
 * the days of the week are in days, see EVERY_DAY, or 0 when they were not given.
 */
typedef struct
{
   char    *text;
   char    *subject;
   char    *relation;
   char    *object;
   char    *source;
   char    *asks;
   Form     form;
   Wait     wait;
   xBool    positive;
   xBool    guess;
   xBool    whole;
   xBool    changed;
   xBool    done;
   char     from[ ADG_DAY_BYTES ];
   char     until[ ADG_DAY_BYTES ];
   char     since[ ADG_DAY_BYTES ];
   char     with[ WITH_BYTES ];
   int64_t  savedFrom;
   int64_t  savedUntil;
   uint64_t slip;
   int      days;
} Sentence;

#define NO_SENTENCE { .form = FORM_STATEMENT, .positive = T, .savedFrom = INT64_MIN, .savedUntil = INT64_MAX }

/* What the user says to a question. */
typedef enum
{
   REPLY_NONE, /* something else */
   REPLY_YES,
   REPLY_NO,
   REPLY_UNSURE,
   REPLY_LATER,
   REPLY_NEVER
} Reply;

/* The statements that answer a question. Those that say the opposite are left out, unless there is
 * nothing else: "Ala nie mieszka w Krakowie" does not say where she lives.
 */
typedef struct
{
   AdgStatement *all;
   size_t        count;
   xBool         opposite; /* there is nothing else */
   xBool         apart;    /* they are not exactly those found by the parts of the question */
} Answers;


/* Everything that waits for the next message of the user, see unsettled and the others below it. */
typedef struct
{
   Sentence unsettled;
   Sentence waiting;
   Sentence shown;
   Sentence kept;
   Sentence missing;
   Sentence replaced;
   char    *unfinished;
   char    *halfDone;
   char    *openText;
   char    *shortened;
   uint64_t questionId;
} Pending;

/* A question of the user that had no answer, in the words in which it was asked. */
typedef struct
{
   char    *text;
   int64_t  when;    /* when the user asked it for the last time */
   uint64_t times;   /* how many times it was asked back without an answer */
   int64_t  askedAt; /* when it was asked back for the last time, 0 when never */
} Open;

/* All of them, the oldest first. The texts lie in data. */
typedef struct
{
   char *data;
   Open  all[ OPEN_ROOM ];
   int   count;
   xBool lost; /* the file cannot be read, and then it is not overwritten */
} OpenList;

static WebWindow *window = NULL;
static char       ownFolder[ 1000 ];
static char       folder[ 1024 ];
static char       settingsFile[ 1024 ];
static char       memoryFile[ 1024 ];
static char       openFile[ 1024 ];

/* The list of chats and the account are placed in the side bar. The settings
 * are shown in a dialog with one page for every section.
 */
#define SECTIONS 5

static WebControl *list;
static WebControl *chatView;
static WebControl *account;
static WebControl *settings;
static WebControl *sections;
static WebControl *pages[ SECTIONS ];

static const char *sectionIds[ SECTIONS ] = { "general", "profile", "memory", "data", "about" };

/* The text of these controls is changed together with the language. */
static WebControl *newButton;
static WebControl *themeChoice;
static WebControl *languageCombo;
static WebControl *nameEdit;
static WebControl *memoryLabel;
static WebControl *dataLabel;
static WebControl *copyLabel;
static WebControl *copyButton;
static WebControl *aboutLabel;

/* Everything kept in the memory, the newest at the top. */
static WebControl *memoryList;

/* What is known about the user. The first choice is everything, and then come the parts. */
static WebControl *profileCombo;
static WebControl *profileLabel;
static WebControl *profileList;

/* The settings. It is noted in changed that something has not been saved yet.
 */
static char     userName[ USER_BYTES ] = "";
static WebTheme theme                  = WEB_THEME_LIGHT;
static int      language               = 0;
static xBool    changed                = F;

/* The day of the last question of the day and the number of the experience it is
 * about. The number is 0 when something was already written after the question, and
 * OPEN_ID when a question of the user was asked back. The questions of the day since
 * the last one drawn are counted in askedCount.
 */
#define OPEN_ID UINT64_MAX

static char     askedDay[ ADG_DAY_BYTES ] = "";
static uint64_t askedId                   = 0;
static int      askedCount                = 0;

/* The last day on which it was looked what to remind of. */
static char remindedDay[ ADG_DAY_BYTES ] = "";

/* The day on which the program has begun the open chat, and the time when the user last did
 * something in the window.
 */
static char   begunDay[ ADG_DAY_BYTES ] = "";
static time_t touched                   = 0;

static xBool saveSettings( void );

/* The codes of the languages are written to the settings file and the names are
 * shown in the settings.
 */
#define LANGUAGES 2

static const char *languageCodes[ LANGUAGES ] = { "en", "pl" };
static const char *languageNames[ LANGUAGES ] = { "English", "Polski" };

/* Everything shown by the program is collected here. To add a language, one
 * more column is added.
 */
typedef enum
{
   SAY_NEW_CHAT,
   SAY_CHAT,
   SAY_MEMORY,
   SAY_SETTINGS,
   SAY_ABOUT,
   SAY_QUIT,
   SAY_GENERAL,
   SAY_PROFILE,
   SAY_DATA,
   SAY_THEME,
   SAY_LIGHT,
   SAY_DARK,
   SAY_SYSTEM,
   SAY_LANGUAGE,
   SAY_NAME,
   SAY_USER,
   SAY_FOLDER,
   SAY_BUILT,
   SAY_FROM_MEMORY,
   SAY_CHAT_SAVE,
   SAY_CHAT_LOAD,
   SAY_CHAT_DELETE,
   SAY_CHAT_RENAME,
   SAY_SETTINGS_SAVE,
   SAY_SEND,
   SAY_STOP,
   SAY_MORE,
   SAY_RENAME,
   SAY_DELETE,
   SAY_SURE,
   SAY_CLOSE,
   SAY_NOT,
   SAY_WHO,
   SAY_WHAT,
   SAY_KEPT,
   SAY_SETTLED,
   SAY_YES,
   SAY_NO,
   SAY_UNTRUE,
   SAY_UNKNOWN,
   SAY_UNKNOWN_IF,
   SAY_UNKNOWN_END,
   SAY_CONFLICT,
   SAY_COUNTS,
   SAY_WHICH,
   SAY_TRUE,
   SAY_STILL,
   SAY_HAPPENED,
   SAY_IS_DONE,
   SAY_WAITING,
   SAY_UNSURE,
   SAY_LATER,
   SAY_NEVER,
   SAY_NOT_ASKING,
   SAY_OTHERWISE,
   SAY_CORRECTED,
   SAY_REMINDER,
   SAY_DAILY,
   SAY_QUESTION,
   SAY_NO_QUESTION,
   SAY_QUOTED,
   SAY_WHY_CONFLICT,
   SAY_WHY_OTHERS,
   SAY_WHY_ASSUMED,
   SAY_WHY_ONE,
   SAY_WHY_LEAST,
   SAY_WHY_PLAN,
   SAY_WHY_DRAWN,
   SAY_WHY_OPEN,
   SAY_OR_LATER,
   SAY_OPEN,
   SAY_NO_OPEN,
   SAY_EARLIER,
   SAY_NEWER,
   SAY_USER_SAID,
   SAY_ASSUMPTION,
   SAY_ONLY_OTHERS,
   SAY_OTHERS,
   SAY_CONFIRMED,
   SAY_STRENGTH,
   SAY_ENDED,
   SAY_OVER,
   SAY_PLANNED,
   SAY_PASSED,
   SAY_NOT_TOLD,
   SAY_SINCE,
   SAY_UNTIL,
   SAY_UNTIL_END,
   SAY_IN_YEAR,
   SAY_YEAR,
   SAY_IN_WEEK,
   SAY_WEEK,
   SAY_TODAY,
   SAY_TOMORROW,
   SAY_IN_TWO_DAYS,
   SAY_IN_DAYS,
   SAY_YESTERDAY,
   SAY_TWO_DAYS_AGO,
   SAY_DAYS_AGO,
   SAY_WHEN_UNKNOWN,
   SAY_WHEN_MISSING,
   SAY_WITH_UNKNOWN,
   SAY_ALSO,
   SAY_NOTHING_THEN,
   SAY_SAVED_THEN,
   SAY_KNEW,
   SAY_KNEW_NOTHING,
   SAY_PLANS,
   SAY_NO_PLANS,
   SAY_TASKS,
   SAY_NO_TASKS,
   SAY_HABITS_TOLD,
   SAY_HABITS_SEEN,
   SAY_HABITS_OLD,
   SAY_HABIT_TIMES,
   SAY_HABIT_LAST,
   SAY_HABIT_NUMBERS,
   SAY_HABIT_LATEST,
   SAY_HABIT_COUNTED,
   SAY_HABIT_YEAR,
   SAY_ONCE,
   SAY_TIMES,
   SAY_HABIT_IF,
   SAY_HABIT_MEANS,
   SAY_HABIT_NEAREST,
   SAY_HABIT_BEFORE,
   SAY_NO_HABITS,
   SAY_NO_HABIT_THEN,
   SAY_NO_HABIT_DAY,
   SAY_USUALLY,
   SAY_CONCLUDED,
   SAY_CLOSED,
   SAY_PART_SELF,
   SAY_PART_LIKES,
   SAY_PART_AIMS,
   SAY_PART_HABITS,
   SAY_PART_PLANS,
   SAY_PART_PEOPLE,
   SAY_PART_MANNERS,
   SAY_PART_PAST,
   SAY_PROFILE_ALL,
   SAY_PROFILE_SHOW,
   SAY_PROFILE_KNOWN,
   SAY_PROFILE_MORE,
   SAY_PROFILE_PAGE,
   SAY_PROFILE_NONE,
   SAY_PROFILE_DELETE,
   SAY_NOT_HABIT,
   SAY_TASK_HINT,
   SAY_TASK_DONE,
   SAY_TASK_OPEN,
   SAY_PLAN_DONE,
   SAY_PLAN_FAILED,
   SAY_NEW_TIME,
   SAY_REMIND_WHEN,
   SAY_REMIND_AGAIN,
   SAY_REMIND_WHAT,
   SAY_REMIND_THEN,
   SAY_REMIND_TODAY,
   SAY_REMIND_OFF,
   SAY_REMIND_DAY,
   SAY_CHANGED,
   SAY_TASK_WHICH,
   SAY_HOW,
   SAY_SOURCES,
   SAY_ALL_RECORDS,
   SAY_RECORD,
   SAY_RECALLED,
   SAY_FROM_USER,
   SAY_DECIDED,
   SAY_ASSUMED,
   SAY_REPORTED,
   SAY_CONFLICTING,
   SAY_PLAN,
   SAY_WAS_PLAN,
   SAY_PROBABLY_YES,
   SAY_PROBABLY_NO,
   SAY_FOLLOWS,
   SAY_ONLY_FOLLOWS,
   SAY_EXCEPTIONS,
   SAY_LIKELY,
   SAY_OTHERWISE_FOLLOWS,
   SAY_MAY_FOLLOW,
   SAY_CHOOSE,
   SAY_OR,
   SAY_SOME_DAYS,
   SAY_NEAREST,
   SAY_NOT_SURE,
   SAY_PERHAPS,
   SAY_CONNECTED,
   SAY_MORE_FOUND,
   SAY_HIDDEN,
   SAY_NO_RECORD,
   SAY_IF_KNOWN,
   SAY_MISSING,
   SAY_SAVE,
   SAY_INSTEAD,
   SAY_WRONG,
   SAY_YES_NO,
   SAY_NOT_SAVED,
   SAY_TRACK,
   SAY_TRACK_ONE,
   SAY_TRACK_TWO,
   SAY_TRACK_MORE,
   SAY_TRACK_SETTLED,
   SAY_TRACK_OTHERS,
   SAY_TRACK_COUNT,
   SAY_FINE,
   SAY_HELLO,
   SAY_NOT_UNDERSTOOD,
   SAY_COMPLEX,
   SAY_NO_VERB,
   SAY_NO_VERB_ASKED,
   SAY_NO_NAME,
   SAY_NO_TIME,
   SAY_NO_MANNER,
   SAY_ANSWER_SHORT,
   SAY_ANSWER_FULL,
   SAY_ASK_DAILY,
   SAY_ASK_NOT,
   SAY_REMIND_DAILY,
   SAY_REMIND_NOT,
   SAY_SILENT,
   SAY_TALK,
   SAY_TALK_HOURS,
   SAY_TOPIC_ASK,
   SAY_TOPIC_REMIND,
   SAY_TOPIC_NOT,
   SAY_AT_THAT_TIME,
   SAY_UNDO,
   SAY_ABOUT_NOTHING,
   SAY_SAME,
   SAY_SAME_AND,
   SAY_SAME_END,
   SAY_RECORDS,
   SAY_OUTDATED,
   SAY_STATEMENTS,
   SAY_NOTHING,
   SAY_RECORD_CORRECT,
   SAY_RECORD_DELETE,
   SAY_DELETED,
   SAY_COPY,
   SAY_COPY_DELETE,
   SAY_MEMORY_SAVE,
   SAY_MEMORY_OPEN,
   SAY_MEMORY_DAMAGED,
   SAY_MEMORY_NEWER,
   SAY_RECALLS_SAVE,
   SAY_ASKED_SAVE,
   SAYINGS
} Saying;

static const char *sayings[ SAYINGS ][ LANGUAGES ] = {
   [SAY_NEW_CHAT]       = { "New chat", "Nowa rozmowa" },
   [SAY_CHAT]           = { "Chat", "Rozmowa" },
   [SAY_MEMORY]         = { "Memory", "Pamięć" },
   [SAY_SETTINGS]       = { "Settings", "Ustawienia" },
   [SAY_ABOUT]          = { "About", "Informacje" },
   [SAY_QUIT]           = { "Quit", "Zakończ" },
   [SAY_GENERAL]        = { "General", "Ogólne" },
   [SAY_PROFILE]        = { "Profile", "Profil" },
   [SAY_DATA]           = { "Data", "Dane" },
   [SAY_THEME]          = { "Theme", "Motyw" },
   [SAY_LIGHT]          = { "☼\nLight", "☼\nJasny" },
   [SAY_DARK]           = { "☾\nDark", "☾\nCiemny" },
   [SAY_SYSTEM]         = { "◐\nSystem", "◐\nSystem" },
   [SAY_LANGUAGE]       = { "Language", "Język" },
   [SAY_NAME]           = { "Name", "Nazwa" },
   [SAY_USER]           = { "User", "Użytkownik" },
   [SAY_FOLDER]         = { "The memory and the chats are text files on this computer, in the folder:",
                            "Pamięć i rozmowy to pliki tekstowe na tym komputerze, w folderze:" },
   [SAY_BUILT]          = { "built", "zbudowane" },
   [SAY_FROM_MEMORY]    = { "The answers come from the memory and not from a language model.",
                            "Odpowiedzi pochodzą z pamięci, a nie z modelu językowego." },
   [SAY_CHAT_SAVE]      = { "The chat was not saved", "Nie zapisano rozmowy" },
   [SAY_CHAT_LOAD]      = { "The chat was not loaded", "Nie wczytano rozmowy" },
   [SAY_CHAT_DELETE]    = { "The chat was not deleted", "Nie usunięto rozmowy" },
   [SAY_CHAT_RENAME]    = { "The chat was not renamed", "Nie zmieniono nazwy rozmowy" },
   [SAY_SETTINGS_SAVE]  = { "The settings were not saved", "Nie zapisano ustawień" },
   [SAY_SEND]           = { "Send", "Wyślij" },
   [SAY_STOP]           = { "Stop", "Zatrzymaj" },
   [SAY_MORE]           = { "More", "Więcej" },
   [SAY_RENAME]         = { "Edit", "Popraw" },
   [SAY_DELETE]         = { "Delete", "Usuń" },
   [SAY_SURE]           = { "Delete?", "Usunąć?" },
   [SAY_CLOSE]          = { "Close", "Zamknij" },
   [SAY_NOT]            = { "not", "nie" },
   [SAY_WHO]            = { "who", "kto" },
   [SAY_WHAT]           = { "what", "co" },
   [SAY_KEPT]           = { "Saved as no. %" PRIu64 ": ", "Zapisane jako nr %" PRIu64 ": " },
   [SAY_SETTLED]        = { "Settled.", "Ustalone." },
   [SAY_YES]            = { "Yes: ", "Tak: " },
   [SAY_NO]             = { "No: ", "Nie: " },
   [SAY_UNTRUE]         = { "it is not true that ", "to nieprawda, że " },
   [SAY_UNKNOWN]        = { "I don't know: ", "Nie wiem, " },
   [SAY_UNKNOWN_IF]     = { "", "czy " },
   [SAY_UNKNOWN_END]    = { "?", "." },
   [SAY_CONFLICT]       = { "Contradiction: ", "Sprzeczność: " },
   [SAY_COUNTS]         = { "? For: %zu, against: %zu.", "? Na tak: %zu, na nie: %zu." },
   [SAY_WHICH]          = { "Answer: yes, no, I don't know, not now or don't ask.",
                            "Odpowiedz: tak, nie, nie wiem, nie teraz albo nie pytaj." },
   [SAY_TRUE]           = { " Is it true?", " Czy to prawda?" },
   [SAY_STILL]          = { " Is it still true?", " Czy to nadal prawda?" },
   [SAY_HAPPENED]       = { " Did it happen?", " Czy tak się stało?" },
   [SAY_IS_DONE]        = { " Is it done?", " Czy to już zrobione?" },
   [SAY_WAITING]        = { "My question is still waiting: yes, no, I don't know, not now or don't ask.",
                            "Moje pytanie nadal czeka: tak, nie, nie wiem, nie teraz albo nie pytaj." },
   [SAY_UNSURE]         = { "It stays as it is.", "Zostaje tak, jak jest." },
   [SAY_LATER]          = { "All right, another time.", "Dobrze, innym razem." },
   [SAY_NEVER]          = { "All right, I will not ask about it any more.", "Dobrze, nie będę o to pytać." },
   [SAY_NOT_ASKING]     = { "No question of mine is waiting now. The question of the day can be answered also with: "
                            "not now or don't ask.",
                            "Nie czeka teraz żadne moje pytanie. Na pytanie dnia można odpowiedzieć też: nie teraz "
                            "albo nie pytaj." },
   [SAY_OTHERWISE]      = { " The memory said otherwise.", " W pamięci było inaczej." },
   [SAY_CORRECTED]      = { "Corrected.", "Poprawione." },
   [SAY_REMINDER]       = { "Reminder for today:", "Przypomnienie na dziś:" },
   [SAY_DAILY]          = { "Question for today: ", "Pytanie na dziś: " },
   [SAY_QUESTION]       = { "Question: ", "Pytanie: " },
   [SAY_NO_QUESTION]    = { "I have nothing to ask about.", "Nie mam o co pytać." },
   [SAY_QUOTED]         = { "“%s”", "„%s”" },
   [SAY_WHY_CONFLICT]   = { "I ask because the records contradict each other.", "Pytam, bo zapisy są sprzeczne." },
   [SAY_WHY_OTHERS]     = { "I ask because I know it only from other people.", "Pytam, bo wiem to tylko od innych." },
   [SAY_WHY_ASSUMED]    = { "I ask because it is only an assumption.", "Pytam, bo to tylko założenie." },
   [SAY_WHY_ONE]        = { "I ask because I have only one record of it.", "Pytam, bo mam o tym tylko jeden zapis." },
   [SAY_WHY_LEAST]      = { "I ask because it is the least certain matter. Records: %zu.",
                            "Pytam, bo to teraz najmniej pewna sprawa. Zapisy: %zu." },
   [SAY_WHY_PLAN]       = { "I ask because this time has passed.", "Pytam, bo ten czas już minął." },
   [SAY_WHY_DRAWN]      = { "This matter was drawn, to check whether the memory is right.",
                            "Ta sprawa jest wylosowana, żeby sprawdzić, czy pamięć ma rację." },
   [SAY_WHY_OPEN]       = { "It was your question, and I still have no answer to it.",
                            "To było Twoje pytanie i nadal nie mam na nie odpowiedzi." },
   [SAY_OR_LATER]       = { " Otherwise: I don't know, not now or don't ask.",
                            " Albo: nie wiem, nie teraz, nie pytaj." },
   [SAY_OPEN]           = { "Your questions without an answer: %d", "Twoje pytania bez odpowiedzi: %d" },
   [SAY_NO_OPEN]        = { "No question of yours waits for an answer.",
                            "Żadne Twoje pytanie nie czeka na odpowiedź." },
   [SAY_EARLIER]        = { "An earlier record: ", "Wcześniejszy zapis: " },
   [SAY_NEWER]          = { "A newer record: ", "Nowszy zapis: " },
   [SAY_USER_SAID]      = { "I know something else from you: ", "Od Ciebie wiem co innego: " },
   [SAY_ASSUMPTION]     = { " This is only my assumption.", " To tylko moje założenie." },
   [SAY_ONLY_OTHERS]    = { " I know it only from other people.", " Wiem to tylko od innych." },
   [SAY_OTHERS]         = { " Other people say otherwise: %zu.", " Inni mówią inaczej: %zu." },
   [SAY_CONFIRMED]      = { " Confirmations: %zu%s.", " Potwierdzenia: %zu%s." },
   [SAY_STRENGTH]       = { " Strength: %" PRIu64 ".%" PRIu64 ".", " Siła: %" PRIu64 ",%" PRIu64 "." },
   [SAY_ENDED]          = { "Not any more: ", "Już nie: " },
   [SAY_OVER]           = { "It is over: ", "Już po: " },
   [SAY_PLANNED]        = { "Planned: ", "W planie: " },
   [SAY_PASSED]         = { "It was planned: ", "Był plan: " },
   [SAY_NOT_TOLD]       = { " I don't know whether it happened.", " Nie wiem, czy tak się stało." },
   [SAY_SINCE]          = { "since ", "od " },
   [SAY_UNTIL]          = { "until ", "do " },
   [SAY_UNTIL_END]      = { "until the end of ", "do końca " },
   [SAY_IN_YEAR]        = { "in %s", "w %s roku" },
   [SAY_YEAR]           = { "%s", "%s roku" },
   [SAY_IN_WEEK]        = { "in the week of ", "w tygodniu od " },
   [SAY_WEEK]           = { "the week of ", "tygodnia od " },
   [SAY_TODAY]          = { "today", "dziś" },
   [SAY_TOMORROW]       = { "tomorrow", "jutro" },
   [SAY_IN_TWO_DAYS]    = { "in 2 days", "pojutrze" },
   [SAY_IN_DAYS]        = { "in %d days", "za %d dni" },
   [SAY_YESTERDAY]      = { "yesterday", "wczoraj" },
   [SAY_TWO_DAYS_AGO]   = { "2 days ago", "przedwczoraj" },
   [SAY_DAYS_AGO]       = { "%d days ago", "%d dni temu" },
   [SAY_WHEN_UNKNOWN]   = { "I don't know when. I know only this:", "Nie wiem, kiedy. Wiem tylko tyle:" },
   [SAY_WHEN_MISSING]   = { "If you know, write only when, for example: on Friday.",
                            "Jeśli wiesz, napisz samo kiedy, na przykład: w piątek." },
   [SAY_WITH_UNKNOWN]   = { "I don't know with whom. I know only this:", "Nie wiem, z kim. Wiem tylko tyle:" },
   [SAY_ALSO]           = { "Also:", "Także:" },
   [SAY_NOTHING_THEN]   = { " nothing that I know about.", " nic o tym czasie nie wiem." },
   [SAY_SAVED_THEN]     = { "Records saved then: %zu. You can ask what they are: what was saved %s?",
                            "Zapisano wtedy: %zu. Możesz zapytać: Co zapisano %s?" },
   [SAY_KNEW]           = { " it was known:", " było wiadomo:" },
   [SAY_KNEW_NOTHING]   = { " nothing was known about it yet.", " nic jeszcze nie było o tym wiadomo." },
   [SAY_PLANS]          = { "Plans:", "Plany:" },
   [SAY_NO_PLANS]       = { "I don't know any plans.", "Nie znam żadnych planów." },
   [SAY_TASKS]          = { "Open matters: %zu", "Otwarte sprawy: %zu" },
   [SAY_NO_TASKS]       = { "There are no open matters.", "Nie ma otwartych spraw." },
   [SAY_HABITS_TOLD]    = { "In your words:", "Z Twoich słów:" },
   [SAY_HABITS_SEEN]    = { "Counted from the records, so it is only a conclusion:",
                            "Policzone z zapisów, więc to tylko wniosek:" },
   [SAY_HABITS_OLD]     = { "Not mentioned for some time now:", "Od dłuższego czasu nie było o tym mowy:" },
   [SAY_HABIT_TIMES]    = { "%zu of %zu times", "%zu z %zu razy" },
   [SAY_HABIT_LAST]     = { ", the last time ", ", ostatnio " },
   [SAY_HABIT_NUMBERS]  = { " (no. ", " (nr " },
   [SAY_HABIT_LATEST]   = { " (the latest: no. ", " (ostatnie: nr " },
   [SAY_HABIT_COUNTED]  = { " (in the records: %zu of %zu times)", " (w zapisach: %zu z %zu razy)" },
   [SAY_HABIT_YEAR]     = { "In the last half a year: ", "W ostatnim pół roku: " },
   [SAY_ONCE]           = { "%zu time", "%zu raz" },
   [SAY_TIMES]          = { "%zu times", "%zu razy" },
   [SAY_HABIT_IF]       = { "If it is so, answer: yes. If it is not, answer: no.",
                            "Jeśli tak jest, odpowiedz: tak. Jeśli nie, odpowiedz: nie." },
   [SAY_HABIT_MEANS]    = { " A habit is for me the same matter on the same day of the week: 3 times of 3, 4 of 6 "
                            "or 5 of 9.",
                            " Nawyk to dla mnie ta sama sprawa w ten sam dzień tygodnia: 3 razy na 3, 4 na 6 albo "
                            "5 na 9." },
   [SAY_HABIT_NEAREST]  = { "The closest to it:", "Najbliżej tego:" },
   [SAY_HABIT_BEFORE]   = { "It was so lately:", "Ostatnio było tak:" },
   [SAY_NO_HABITS]      = { "I don't see any habits.", "Nie widzę nawyków." },
   [SAY_NO_HABIT_THEN]  = { "I see nothing regular", "Nie widzę niczego stałego" },
   [SAY_NO_HABIT_DAY]   = { "I see no regular day. ", "Nie widzę stałego dnia. " },
   [SAY_USUALLY]        = { "Usually ", "Zwykle " },
   [SAY_CONCLUDED]      = { " (conclusion)", " (wniosek)" },
   [SAY_CLOSED]         = { "closed matter: ", "zamknięta sprawa: " },
   [SAY_PART_SELF]      = { "About you", "O Tobie" },
   [SAY_PART_LIKES]     = { "Likes and dislikes", "Upodobania" },
   [SAY_PART_AIMS]      = { "Aims", "Cele" },
   [SAY_PART_HABITS]    = { "Habits", "Nawyki" },
   [SAY_PART_PLANS]     = { "Plans and open matters", "Plany i sprawy" },
   [SAY_PART_PEOPLE]    = { "Those close to you", "Bliscy" },
   [SAY_PART_MANNERS]   = { "How I should behave", "Jak mam się zachowywać" },
   [SAY_PART_PAST]      = { "The past", "Przeszłość" },
   [SAY_PROFILE_ALL]    = { "Everything", "Wszystko" },
   [SAY_PROFILE_SHOW]   = { "Show", "Pokaż" },
   [SAY_PROFILE_KNOWN]  = { "This is what I know about you. Matters: %zu", "To wiem o Tobie. Sprawy: %zu" },
   [SAY_PROFILE_MORE]   = { "and more: %zu", "i jeszcze: %zu" },
   [SAY_PROFILE_PAGE]   = { "All of it is in the settings, on the page Profile. There it can be deleted too.",
                            "Całość jest w ustawieniach, na stronie Profil. Tam można też coś usunąć." },
   [SAY_PROFILE_NONE]   = { "I don't know anything about you yet. Write for example: I live in London.",
                            "Nic jeszcze o Tobie nie wiem. Napisz na przykład: Mieszkam w Krakowie." },
   [SAY_PROFILE_DELETE] = { " Delete removes all the records of a matter.",
                            " „Usuń” kasuje wszystkie zapisy danej sprawy." },
   [SAY_NOT_HABIT]      = { "I will not take it for a habit. The records from which it was counted stay.",
                            "Nie będę tego uważać za nawyk. Zapisy, z których to wynika, zostają." },
   [SAY_TASK_HINT]      = { "When one of them is done, write it, for example: milk done.",
                            "Gdy któraś będzie załatwiona, napisz to, na przykład: mleko kupione." },
   [SAY_TASK_DONE]      = { "This matter is closed: ", "Ta sprawa jest zamknięta: " },
   [SAY_TASK_OPEN]      = { "This matter is still open: ", "Ta sprawa jest nadal otwarta: " },
   [SAY_PLAN_DONE]      = { "The plan has come true: ", "Plan się spełnił: " },
   [SAY_PLAN_FAILED]    = { "The plan has not come true: ", "Plan się nie spełnił: " },
   [SAY_NEW_TIME]       = { "If it has a new time, write it, for example: tomorrow.",
                            "Jeśli ma nowy termin, napisz go, na przykład: jutro." },
   [SAY_REMIND_WHEN]    = { "On which day shall I remind you? Write for example: tomorrow.",
                            "Którego dnia przypomnieć? Napisz na przykład: jutro." },
   [SAY_REMIND_AGAIN]   = { "I don't know on which day to remind you. Write it once more with the day.",
                            "Nie wiem, którego dnia przypomnieć. Napisz to jeszcze raz razem z dniem." },
   [SAY_REMIND_THEN]    = { "I will remind you once, between %s and %s, if the window is open then.",
                            "Przypomnę raz, między %s a %s, jeśli okno będzie wtedy otwarte." },
   [SAY_REMIND_OFF]     = { "I will not remind you of it, because you don't want to be reminded then. This wish is in "
                            "the settings, on the page Profile.",
                            "Nie przypomnę o tym, bo według pamięci mam wtedy nie przypominać. To życzenie jest w "
                            "ustawieniach, na stronie Profil." },
   [SAY_REMIND_DAY]     = { "I remind only of what has its day. Write for example: Remind me tomorrow to buy milk.",
                            "Przypominam tylko o tym, co ma swój dzień. Napisz na przykład: Przypomnij mi jutro, żeby "
                            "kupić mleko." },
   [SAY_REMIND_TODAY]   = { "I remind once a day of what was saved earlier, so I will not remind you of it today.",
                            "Przypominam raz dziennie o tym, co zapisano wcześniej, więc dziś już o tym nie "
                            "przypomnę." },
   [SAY_REMIND_WHAT]    = { "I don't know what to remind you of. Write for example: Remind me tomorrow to buy milk.",
                            "Nie wiem, o czym przypomnieć. Napisz na przykład: Przypomnij mi jutro, żeby kupić "
                            "mleko." },
   [SAY_CHANGED]        = { "Write what has changed, for example: Tomorrow I have a meeting.",
                            "Napisz, co się zmieniło, na przykład: dziś nie idę do lekarza." },
   [SAY_TASK_WHICH]     = { "Which matter is done? Write also what it was about, for example: milk done.",
                            "Która sprawa jest załatwiona? Napisz też, o co chodzi, na przykład: mleko kupione." },
   [SAY_HOW]            = { "How I know:", "Skąd to wiem:" },
   [SAY_SOURCES]        = { "Under every answer there are the records from which I know it. All of them are in the "
                            "settings, on the page Memory.",
                            "Pod każdą odpowiedzią są zapisy, z których ją znam. Wszystkie są w ustawieniach, na "
                            "stronie Pamięć." },
   [SAY_ALL_RECORDS]    = { "All the records are in the settings, on the page Memory.",
                            "Wszystkie zapisy są w ustawieniach, na stronie Pamięć." },
   [SAY_RECORD]         = { "no. %" PRIu64 ", ", "nr %" PRIu64 ", " },
   [SAY_RECALLED]       = { " (recalled: %" PRIu64 ")", " (przywołania: %" PRIu64 ")" },
   [SAY_FROM_USER]      = { "user", "użytkownik" },
   [SAY_DECIDED]        = { " (settled)", " (ustalone)" },
   [SAY_ASSUMED]        = { " (assumption)", " (założenie)" },
   [SAY_REPORTED]       = { " (from other people)", " (od innych)" },
   [SAY_CONFLICTING]    = { " (contradiction)", " (sprzeczność)" },
   [SAY_PLAN]           = { " (plan)", " (plan)" },
   [SAY_WAS_PLAN]       = { " (it was planned)", " (był w planie)" },
   [SAY_PROBABLY_YES]   = { "Probably yes: ", "Pewnie tak: " },
   [SAY_PROBABLY_NO]    = { "Probably no: ", "Pewnie nie: " },
   [SAY_FOLLOWS]        = { "It is only a conclusion. It follows from this:", "To tylko wniosek. Wynika z tego:" },
   [SAY_ONLY_FOLLOWS]   = { ". It is only a conclusion.", ". To tylko wniosek." },
   [SAY_EXCEPTIONS]     = { "Exceptions:", "Wyjątki:" },
   [SAY_LIKELY]         = { "Probably also:", "Pewnie też:" },
   [SAY_OTHERWISE_FOLLOWS] = { "Something else follows from other records:", "Z innych zapisów wynika co innego:" },
   [SAY_MAY_FOLLOW]     = { "It may follow from this:", "Może to wynikać z tego:" },
   [SAY_CHOOSE]         = { "? Answer: ", "? Odpowiedz: " },
   [SAY_OR]             = { " or ", " albo " },
   [SAY_SOME_DAYS]      = { "I know it only about some of the days.", "Wiem to tylko o niektórych dniach." },
   [SAY_NEAREST]        = { "The closest things I know:", "Najbliższe, co wiem:" },
   [SAY_NOT_SURE]       = { "I don't know for sure.", "Nie wiem na pewno." },
   [SAY_PERHAPS]        = { "Perhaps it is about this:", "Może chodzi o to:" },
   [SAY_CONNECTED]      = { "Also connected with it:", "Ma z tym związek także:" },
   [SAY_MORE_FOUND]     = { "More statements fit: %zu. One more word would help.",
                            "Pasuje ich więcej: %zu. Pomoże jeszcze jedno słowo." },
   [SAY_HIDDEN]         = { "Records with a password are not shown here: %zu. Ask about the password.",
                            "Nie pokazuję tu zapisów z hasłem: %zu. Zapytaj wprost o hasło." },
   [SAY_NO_RECORD]      = { "I have no record about: ", "Nie mam żadnego zapisu o: " },
   [SAY_IF_KNOWN]       = { "If you know, answer: yes or no.", "Jeśli wiesz, odpowiedz: tak albo nie." },
   [SAY_MISSING]        = { "If you know, write only the answer.", "Jeśli wiesz, napisz samą odpowiedź." },
   [SAY_SAVE]           = { "Shall I save: ", "Zapisać: " },
   [SAY_WRONG]          = { "Write it as it should be, for example: no, tea.",
                            "Napisz, jak ma być, na przykład: nie, herbatę." },
   [SAY_INSTEAD]        = { "Shall I correct it to: ", "Poprawić na: " },
   [SAY_YES_NO]         = { "? Answer: yes or no.", "? Odpowiedz: tak albo nie." },
   [SAY_NOT_SAVED]      = { "All right, nothing was saved.", "Dobrze, nic nie zapisuję." },
   [SAY_TRACK]          = { "How often the memory was right when it was checked:",
                            "Ile razy pamięć miała rację, gdy była sprawdzana:" },
   [SAY_TRACK_ONE]      = { "one record: ", "jeden zapis: " },
   [SAY_TRACK_TWO]      = { "two records: ", "dwa zapisy: " },
   [SAY_TRACK_MORE]     = { "three records or more: ", "trzy zapisy lub więcej: " },
   [SAY_TRACK_SETTLED]  = { "settled before: ", "ustalone wcześniej: " },
   [SAY_TRACK_OTHERS]   = { "assumptions and words of other people: ", "założenia i słowa innych: " },
   [SAY_TRACK_COUNT]    = { "%zu of %zu", "%zu z %zu" },
   [SAY_FINE]           = { "All right.", "Dobrze." },
   [SAY_HELLO]          = { "Hello!", "Cześć!" },
   [SAY_NOT_UNDERSTOOD] = { "I don't understand. Write who, a verb and what, for example: Ala likes coffee. "
                            "You can ask: Who likes coffee? What do you know about Ala?",
                            "Nie rozumiem. Napisz: kto, czasownik, co, na przykład: Ala lubi kawę. "
                            "Możesz zapytać: Kto lubi kawę? Co lubi Ala? Co wiesz o Ali?" },
   [SAY_COMPLEX]        = { "This sentence is too complex and was not saved. Divide it into shorter ones, without "
                            "commas and with one verb each.",
                            "To zdanie jest zbyt złożone, więc nic nie zapisuję. Podziel je na krótsze, bez przecinków "
                            "i z jednym czasownikiem." },
   [SAY_NO_VERB]        = { "I don't know any verb here yet. Which word says what is happening? Write only that word.",
                            "Nie znam tu jeszcze czasownika. Które słowo mówi, co się dzieje? Napisz tylko to słowo." },
   [SAY_NO_VERB_ASKED]  = { "I don't know. I have not met any verb from this question yet.",
                            "Nie wiem. Nie znam jeszcze czasownika z tego pytania." },
   [SAY_NO_NAME]        = { "I don't know whom or what you mean. Write the name instead of the pronoun.",
                            "Nie wiem, o kim lub o czym mowa. Zamiast zaimka napisz nazwę." },
   [SAY_NO_TIME]        = { "I don't know exactly when. Give a day, a month or a year, for example: yesterday, "
                            "on Friday, since May, 2026-12-24.",
                            "Nie wiem, kiedy dokładnie. Podaj dzień, miesiąc albo rok, na przykład: wczoraj, w piątek, "
                            "od maja, 24 grudnia 2026." },
   [SAY_NO_MANNER]      = { "I don't understand how I should behave, so nothing was saved. I understand for example: "
                            "answer briefly, answer in full, don't ask me questions, don't remind me, don't disturb "
                            "me after 20. You can add when, for example: in the morning, on weekends.",
                            "Nie rozumiem, jak mam się zachowywać, więc nic nie zapisuję. Rozumiem na przykład: "
                            "odpowiadaj krótko, odpowiadaj pełnie, nie zadawaj mi pytań, nie pytaj mnie o pracę, nie "
                            "przypominaj mi, nie odzywaj się po 20. Można dodać kiedy, na przykład: rano, w "
                            "weekendy." },
   [SAY_ANSWER_SHORT]   = { "I will %sanswer briefly. The records are shown after: How do you know?",
                            "Będę %sodpowiadać krótko. Zapisy pokaże pytanie: Skąd to wiesz?" },
   [SAY_ANSWER_FULL]    = { "I will %sanswer in full, with the records from which I know it.",
                            "Będę %sodpowiadać pełnie, razem z zapisami, z których to wiem." },
   [SAY_ASK_DAILY]      = { "I can %sask one question a day.", "Mogę %szadać jedno pytanie dziennie." },
   [SAY_ASK_NOT]        = { "I will not %sask the question of the day. You can still write: ask me.",
                            "Nie będę %szadawać pytania dnia. Nadal można napisać: Zapytaj mnie." },
   [SAY_REMIND_DAILY]   = { "I can %sremind you once a day of what is for this day.",
                            "Mogę %sprzypomnieć raz dziennie o tym, co jest na ten dzień." },
   [SAY_REMIND_NOT]     = { "I will not %sremind you of anything.", "Nie będę %so niczym przypominać." },
   [SAY_SILENT]         = { "I will not %sbegin a chat by myself.", "Nie będę %szaczynać rozmowy." },
   [SAY_TALK]           = { "I can %sbegin a chat by myself.", "Mogę %szaczynać rozmowę." },
   [SAY_TALK_HOURS]     = { "I can begin a chat by myself between %s and %s.",
                            "Mogę zaczynać rozmowę między %s a %s." },
   [SAY_TOPIC_ASK]      = { "I can ask about it.", "Mogę o to pytać." },
   [SAY_TOPIC_REMIND]   = { "I can remind you of it.", "Mogę o tym przypominać." },
   [SAY_TOPIC_NOT]      = { "I will not remind you of it.", "Nie będę o tym przypominać." },
   [SAY_AT_THAT_TIME]   = { "then ", "wtedy " },
   [SAY_UNDO]           = { "It can be undone in the settings, on the page Profile.",
                            "Można to cofnąć w ustawieniach, na stronie Profil." },
   [SAY_ABOUT_NOTHING]  = { "I don't know anything about: ", "Nic nie wiem o: " },
   [SAY_SAME]           = { "Are “", "Czy „" },
   [SAY_SAME_AND]       = { "” and “", "” i „" },
   [SAY_SAME_END]       = { "” the same? Answer yes or no.", "” to to samo? Odpowiedz: tak albo nie." },
   [SAY_RECORDS]        = { "Records: %zu", "Zapisy: %zu" },
   [SAY_OUTDATED]       = { " (outdated: %zu)", " (nieaktualne: %zu)" },
   [SAY_STATEMENTS]     = { "Statements: %zu", "Sprawy: %zu" },
   [SAY_NOTHING]        = { "I don't know anything.", "Nic nie wiem." },
   [SAY_RECORD_CORRECT] = { "The record was not corrected", "Nie poprawiono zapisu" },
   [SAY_RECORD_DELETE]  = { "The record was not deleted", "Nie usunięto zapisu" },
   [SAY_DELETED]        = { "Deleted from the memory. The sentence is still in the chat: ",
                            "Usunięte z pamięci. To zdanie jest jeszcze w rozmowie: " },
   [SAY_COPY]           = { "The memory from before the change of its format is in the file memory.txt.1. It still has "
                            "also what you delete from the memory.",
                            "Pamięć sprzed zmiany formatu jest w pliku memory.txt.1. Zostaje w nim także to, "
                            "co usuwasz z pamięci." },
   [SAY_COPY_DELETE]    = { "Delete this copy", "Usuń tę kopię" },
   [SAY_MEMORY_SAVE]    = { "The memory file was not saved. Nothing has been changed in it.",
                            "Nie zapisano pliku pamięci. Nic nie zostało w nim zmienione." },
   [SAY_MEMORY_OPEN]    = { "The memory file cannot be opened", "Nie można otworzyć pliku pamięci" },
   [SAY_MEMORY_DAMAGED] = { "The memory file is damaged in line %zu. Nothing has been changed in it.",
                            "Plik pamięci jest uszkodzony w linii %zu. Nic nie zostało w nim zmienione." },
   [SAY_MEMORY_NEWER]   = { "The memory file is from a newer version of the program. Nothing has been changed in it.",
                            "Plik pamięci jest z nowszej wersji programu. Nic nie zostało w nim zmienione." },
   [SAY_RECALLS_SAVE]   = { "The recalls were not saved.", "Nie zapisano przywołań." },
   [SAY_ASKED_SAVE]     = { "The question was not noted.", "Nie zanotowano pytania." },
};

/* Gives a text in the chosen language. */
static const char *say( Saying saying )
{
   return sayings[ saying ][ language ];
}

/* The chat that is open now. Its file name without the extension is kept in
 * current, which stays empty until the first save.
 */
static Chat chat = { NULL, NULL, 0, 0 };
static char current[ ID_BYTES ] = "";

/* A statement that waits for the next answer, yes or no. There is none when its text
 * is NULL.
 */
static Sentence unsettled = NO_SENTENCE;

/* When unsettled asks whether two words are the same, or whether something is so for every one of a kind,
 * this sentence is answered again after the reply.
 */
static Sentence waiting = NO_SENTENCE;

/* The only statement of the last answer. It can be confirmed or denied at once, without
 * being asked about.
 */
static Sentence shown = NO_SENTENCE;

/* The statement saved last. A slip can be corrected in the next message: nie, w Łodzi. */
static Sentence kept = NO_SENTENCE;

/* A question with one part missing that has no answer. The next message can be this part. */
static Sentence missing = NO_SENTENCE;

/* The statement that is denied when the one that waits is saved instead of it. */
static Sentence replaced = NO_SENTENCE;

/* A statement with no known verb. It is saved when the verb is pointed at. */
static char *unfinished = NULL;

/* "Kupione", when it was asked what. Otherwise NULL. */
static char *halfDone = NULL;

/* The experience about which the program has asked by itself, or 0. */
static uint64_t questionId = 0;

/* The question of the user that was asked back. Otherwise NULL. Its answer is taken by unsettled or missing. */
static char *openText = NULL;

/* The question that was answered in short. Otherwise NULL. After "skąd to wiesz?" it is answered in full. */
static char *shortened = NULL;

/* The last question was answered with "nie wiem". */
static xBool unknown = F;

/* It is only looked whether a question has an answer by now, so no use is noted. */
static xBool looking = F;

/* The user wants short answers at this time, so only the answer itself is given. */
static xBool brief = F;

/* The last message was about what the program had said before it. */
static xBool replied = F;

/* ---------------------------------------------------------------------------------------------
   Chats
   --------------------------------------------------------------------------------------------- */

static void *grow( void *data, size_t size )
{
   data = realloc( data, size );
   if( data == NULL )
      exit( 1 );

   return data;
}

static void chatAdd( Chat *to, xBool user, WebMark mark, const char *bytes, size_t length )
{
   char *text = grow( NULL, length + 1 );

   memcpy( text, bytes, length );
   text[ length ] = 0;

   if( to->count == to->room )
   {
      to->room  = to->room * 2 + 8;
      to->items = grow( to->items, ( size_t )to->room * sizeof( Message ) );
   }

   to->items[ to->count ].user   = user;
   to->items[ to->count ].mark   = mark;
   to->items[ to->count++ ].text = text;
}

/* T is returned while the chat has nothing else than what the program has begun it with. */
static xBool isBegun( void )
{
   return chat.count == 1 && !chat.items[ 0 ].user;
}

/* When an empty title is given, the chat is named after its first question
 * again.
 */
static void setTitle( Chat *to, const char *bytes, size_t length )
{
   free( to->title );
   to->title = NULL;
   if( length == 0 )
      return;

   to->title = grow( NULL, length + 1 );
   memcpy( to->title, bytes, length );
   to->title[ length ] = 0;
}

static void chatClear( Chat *to )
{
   for( int i = 0; i < to->count; ++i )
      free( to->items[ i ].text );

   free( to->items );
   free( to->title );
   to->title = NULL;
   to->items = NULL;
   to->count = to->room = 0;
}

/* ---------------------------------------------------------------------------------------------
   Text
   --------------------------------------------------------------------------------------------- */

static void put( Text *text, const char *bytes, size_t count )
{
   if( text->length + count + 1 > text->room )
   {
      text->room = ( text->length + count + 1 ) * 2;
      text->data = grow( text->data, text->room );
   }

   memcpy( text->data + text->length, bytes, count );
   text->length += count;
   text->data[ text->length ] = 0;
}

static void putText( Text *text, const char *bytes )
{
   put( text, bytes, strlen( bytes ) );
}

static void putFormat( Text *text, const char *format, ... )
{
   char    line[ 256 ];
   va_list values;

   va_start( values, format );
   vsnprintf( line, sizeof( line ), format, values );
   va_end( values );
   putText( text, line );
}

/* Copies as much text as fits into the buffer. A UTF-8 character is never cut
 * in half at the end.
 */
static void cutText( char *to, size_t size, const char *text, size_t length )
{
   if( length >= size )
   {
      length = size - 1;
      while( length > 0 && ( ( unsigned char )text[ length ] & 0xC0 ) == 0x80 )
         --length;
   }

   memcpy( to, text, length );
   to[ length ] = 0;
}

static void showError( const char *error )
{
   WebChatAdd( chatView, WEB_ROLE_ERROR, error );
}

static void showChat( void )
{
   WebChatClear( chatView );
   for( int i = 0; i < chat.count; ++i )
   {
      const Message *item = &chat.items[ i ];
      const WebRole  role = IIF( item->user, WEB_ROLE_USER, WEB_ROLE_ASSISTANT );

      WebChatSetMark( chatView, WebChatAdd( chatView, role, item->text ), item->mark );
   }
}

/* ---------------------------------------------------------------------------------------------
   The files of the chats
   --------------------------------------------------------------------------------------------- */

/* The folder .adagio is made in the home folder. On Windows it is found through
 * USERPROFILE, because HOME set by MSYS2 can be a path that is not understood by
 * Windows programs.
 */
static void makeFolder( void )
{
#if defined( _WIN32 )
   const char *home = getenv( "USERPROFILE" );
#else
   const char *home = getenv( "HOME" );
#endif

   if( home == NULL )
      home = ".";

   snprintf( ownFolder, sizeof( ownFolder ), "%s/.adagio", home );
   MAKE_FOLDER( ownFolder );
   snprintf( folder, sizeof( folder ), "%s/chats", ownFolder );
   MAKE_FOLDER( folder );
   snprintf( settingsFile, sizeof( settingsFile ), "%s/settings.txt", ownFolder );
   snprintf( memoryFile, sizeof( memoryFile ), "%s/memory.txt", ownFolder );
   snprintf( openFile, sizeof( openFile ), "%s/questions.txt", ownFolder );
}

/* Reads the whole file and adds a zero at the end. The memory has to be
 * released with free. NULL is returned when the file cannot be read.
 */
static char *readFile( const char *path, long *size )
{
   FILE *file = adg_file_open( path, "rb" );
   char *data;

   if( file == NULL )
      return NULL;

   fseek( file, 0, SEEK_END );
   *size = ftell( file );
   rewind( file );
   if( *size < 0 )
   {
      fclose( file );
      return NULL;
   }

   data = grow( NULL, ( size_t )*size + 1 );
   if( fread( data, 1, ( size_t )*size, file ) != ( size_t )*size )
      *size = 0;
   data[ *size ] = 0;
   fclose( file );

   return data;
}

/* Only digits and minuses are allowed in the file name of a chat, so nothing
 * outside the folder can be reached.
 */
static xBool validId( const char *id )
{
   size_t length = strlen( id );

   if( length == 0 || length >= ID_BYTES )
      return F;

   for( size_t i = 0; i < length; ++i )
      if( !( ( id[ i ] >= '0' && id[ i ] <= '9' ) || id[ i ] == '-' ) )
         return F;

   return T;
}

static void pathOf( const char *id, char *path )
{
   snprintf( path, PATH_BYTES, "%s/%s.txt", folder, id );
}

/* The file begins with the header. Then come the title of a renamed chat and all
 * the messages. Each of them starts with a letter and the number of bytes, and
 * the text follows in the next line. T stands for the title, U for the question
 * and A for the answer. After the number of bytes of an answer there can be a
 * second number, which is its mark.
 */
static xBool readChat( const char *id, Chat *to )
{
   char  path[ PATH_BYTES ];
   char *data;
   long  size, at;

   if( !validId( id ) )
      return F;

   pathOf( id, path );
   data = readFile( path, &size );
   if( data == NULL )
      return F;

   at = ( long )strlen( HEADER );
   if( size < at || strncmp( data, HEADER, strlen( HEADER ) ) != 0 )
   {
      free( data );
      return F;
   }

   while( at < size )
   {
      char          kind = data[ at ];
      char         *end;
      unsigned long length;
      long          start;
      WebMark       mark = WEB_MARK_NONE;

      if( ( kind != 'U' && kind != 'A' && kind != 'T' ) || data[ at + 1 ] != ' ' )
         break;

      length = strtoul( data + at + 2, &end, 10 );
      if( kind == 'A' && *end == ' ' && end[ 1 ] >= '0' && end[ 1 ] <= '9' )
      {
         unsigned long number = strtoul( end + 1, &end, 10 );

         mark = IIF( number <= WEB_MARK_GUESS, ( WebMark )number, WEB_MARK_NONE );
      }
      if( *end != '\n' )
         break;

      /* The text and the line end after it have to fit in the rest of the
       * file. Nothing is added to length, which can be the largest number.
       */
      start = ( long )( end + 1 - data );
      if( length >= ( unsigned long )( size - start ) || data[ start + ( long )length ] != '\n' )
         break;

      if( kind == 'T' )
         setTitle( to, data + start, length );
      else
         chatAdd( to, kind == 'U', mark, data + start, length );
      at = start + ( long )length + 1;
   }

   free( data );

   if( at < size )
   {
      chatClear( to );
      return F;
   }

   return T;
}

/* A new chat is named after the time of its first save, for example
 * 20261222-131500. A number is added when the name is already taken.
 */
static void newId( void )
{
   char   base[ 16 ];
   char   path[ PATH_BYTES ];
   time_t now = time( NULL );
   FILE  *file;

   strftime( base, sizeof( base ), "%Y%m%d-%H%M%S", localtime( &now ) );
   for( int n = 0;; ++n )
   {
      if( n == 0 )
         snprintf( current, sizeof( current ), "%s", base );
      else
         snprintf( current, sizeof( current ), "%s-%d", base, n );

      pathOf( current, path );
      file = adg_file_open( path, "rb" );
      if( file == NULL )
         return;
      fclose( file );
   }
}

/* The previous version of the chat is not destroyed when the writing fails, see
 * adg_temp_open.
 */
static xBool writeChat( const char *id, const Chat *from )
{
   char  path[ PATH_BYTES ];
   char *temporary;
   FILE *file;

   pathOf( id, path );
   file = adg_temp_open( path, &temporary );
   if( file == NULL )
      return F;

   fputs( HEADER, file );
   if( from->title != NULL )
      fprintf( file, "T %zu\n%s\n", strlen( from->title ), from->title );

   for( int i = 0; i < from->count; ++i )
   {
      const Message *item = &from->items[ i ];

      fprintf( file, "%c %zu", IIF( item->user, 'U', 'A' ), strlen( item->text ) );
      if( item->mark != WEB_MARK_NONE )
         fprintf( file, " %d", ( int )item->mark );
      fprintf( file, "\n%s\n", item->text );
   }

   return IIF( adg_temp_close( file, path, temporary ), T, F );
}

static xBool save( void )
{
   if( *current == 0 )
      newId();

   return writeChat( current, &chat );
}

/* The given title of a chat, or the beginning of its first question when there is none. */
static void titleOf( const Chat *from, char title[ TITLE_BYTES + 1 ] )
{
   snprintf( title, TITLE_BYTES + 1, "%s", say( SAY_CHAT ) );
   if( from->title != NULL )
      cutText( title, TITLE_BYTES + 1, from->title, strlen( from->title ) );
   else if( from->count > 0 && from->items[ 0 ].text[ 0 ] != 0 )
      cutText( title, TITLE_BYTES + 1, from->items[ 0 ].text, strcspn( from->items[ 0 ].text, "\n" ) );
}

/* F is returned when there is no such chat any more. */
static xBool findTitle( const char *id, char title[ TITLE_BYTES + 1 ] )
{
   Chat read = { NULL, NULL, 0, 0 };

   if( !readChat( id, &read ) )
      return F;
   titleOf( &read, title );
   chatClear( &read );

   return T;
}

static int newer( const void *a, const void *b )
{
   const Entry *x = a;
   const Entry *y = b;

   if( x->time != y->time )
      return IIF( x->time < y->time, 1, -1 );

   return -strcmp( x->id, y->id );
}

/* Shows the list of chats with the newest at the top. */
static void showList( void )
{
   DIR           *dir     = opendir( folder );
   Entry         *entries = NULL;
   int            count   = 0;
   int            space   = 0;
   struct dirent *found;
   const char   **ids, **titles;

   while( dir != NULL && ( found = readdir( dir ) ) != NULL )
   {
      size_t      length = strlen( found->d_name );
      Chat        read   = { NULL, NULL, 0, 0 };
      Entry       entry;
      char        path[ PATH_BYTES ];
      struct stat info;

      if( length < 5 || length - 4 >= ID_BYTES || strcmp( found->d_name + length - 4, ".txt" ) != 0 )
         continue;

      memcpy( entry.id, found->d_name, length - 4 );
      entry.id[ length - 4 ] = 0;
      if( !readChat( entry.id, &read ) )
         continue;

      titleOf( &read, entry.title );
      chatClear( &read );

      pathOf( entry.id, path );
      entry.time = IIF( stat( path, &info ) == 0, info.st_mtime, 0 );

      if( count == space )
      {
         space   = space * 2 + 16;
         entries = grow( entries, ( size_t )space * sizeof( Entry ) );
      }
      entries[ count++ ] = entry;
   }

   if( dir != NULL )
      closedir( dir );

   if( count > 0 )
      qsort( entries, ( size_t )count, sizeof( Entry ), newer );

   ids    = grow( NULL, ( size_t )( count + 1 ) * sizeof( char * ) );
   titles = grow( NULL, ( size_t )( count + 1 ) * sizeof( char * ) );
   for( int i = 0; i < count; ++i )
   {
      ids[ i ]    = entries[ i ].id;
      titles[ i ] = entries[ i ].title;
   }

   WebListSet( list, ids, titles, count );
   WebControlSetValue( list, current );
   free( ids );
   free( titles );
   free( entries );
}

/* ---------------------------------------------------------------------------------------------
   Sentences
   --------------------------------------------------------------------------------------------- */

/* Each of these lists ends with NULL. Small and capital letters are not told apart. */
static const char *yesWords[]   = { "tak", "tak jest", "no tak", "oczywiście", "zgadza się", "owszem", "jasne",
                                    "yes", "of course", NULL };
static const char *noWords[]    = { "nie", "już nie", "nieprawda", "to nieprawda", "not any more", NULL };
static const char *notWords[]   = { "nie", "not", NULL };

/* "No" means yes in spoken Polish, so it is a denial only in English. */
static const char *englishNoWords[] = { "no", NULL };

/* The user does not know, or does not want to be asked now. */
static const char *unsureWords[] = { "nie wiem", "nie pamiętam", "nie mam pojęcia", "nie jestem pewien",
                                     "nie jestem pewna", "trudno powiedzieć", "chyba tak", "chyba nie", "raczej tak",
                                     "raczej nie", "różnie", "i don't know", "not sure", NULL };
static const char *laterWords[]  = { "nie teraz", "później", "potem", "pomiń", "innym razem", "nie, dziękuję",
                                     "nie dziękuję", "nie, dzięki", "not now", "later", "skip", "no, thanks",
                                     "no, thank you", NULL };
static const char *neverWords[]  = { "nie pytaj", "nie pytaj o to", "nie pytaj już", "nie pytaj już o to",
                                     "nie pytaj więcej", "nie pytaj więcej o to", "nie pytaj o to więcej",
                                     "nie pytaj mnie", "nie pytaj mnie o to", "nie pytaj mnie więcej o to",
                                     "nie pytaj mnie o to więcej", "nie pytaj mnie już o to", "przestań pytać",
                                     "przestań o to pytać",
                                     "don't ask", "don't ask about it", "do not ask", "stop asking", NULL };

static const char *selfWords[]  = { "się", NULL };
static const char *fineWords[]  = { "dzięki", "dziękuję", "ok", "okej", "dobrze", "aha", "rozumiem", "trudno", "szkoda",
                                    "nieważne", "thanks", "thank you", "fine", "never mind", NULL };
static const char *helloWords[] = { "cześć", "hej", "witaj", "dzień dobry", "dobry wieczór", "hello", "hi", NULL };

/* With one of these messages a question is requested. */
static const char *askMeWords[] = { "zapytaj", "zapytaj mnie", "ask", "ask me", NULL };

/* With one of these messages the list of what is known is requested. */
static const char *knowWords[] = { "co wiesz", "what do you know", NULL };

/* With one of these messages the list of the questions without an answer is requested. */
static const char *openAsks[] = { "czego nie wiesz", "czego jeszcze nie wiesz", "na co nie znasz odpowiedzi",
                                  "jakie są pytania bez odpowiedzi", "what don't you know", NULL };

/* With one of these messages it is asked what there is for today. */
static const char *remindAsks[] = { "przypomnij", "przypomnij mi", "remind me", NULL };

/* A matter that was asked about or brought up is not done yet. */
static const char *yetWords[] = { "jeszcze nie", "nie, jeszcze nie", "jeszcze nie zrobione", "nie zrobione",
                                  "nie, jeszcze nie zrobione", "niezrobione", "not yet", "no, not yet", NULL };

/* And with one of these messages it is. */
static const char *readyWords[] = { "zrobione", "już zrobione", "tak, zrobione", "tak, już zrobione", "załatwione",
                                    "już załatwione", "tak, załatwione", "tak, już załatwione", "gotowe",
                                    "już gotowe", "done", "already done", "yes, done", NULL };

/* With one of these messages it is asked where the last answer comes from. */
static const char *sourceAsks[] = { "skąd to wiesz", "skąd wiesz", "a skąd to wiesz", "how do you know",
                                    "how do you know that", NULL };

/* A sentence that begins with one of these words is a question, also without a question mark. */
static const char *ifWords[]    = { "czy", NULL };
static const char *whoWords[]   = { "kto", "who", NULL };
static const char *whatWords[]  = { "co", "czego", "kogo", "kim", "czym", "gdzie", "what", "where", NULL };

/* With "jest" these words ask who or what it is, and not where or what kind of a one. */
static const char *whoseWords[] = { "kim", "czym", "co", "kto", "who", "what", NULL };
static const char *whenWords[]  = { "kiedy", "when", NULL };
static const char *otherWords[] = { "jak", "ile", "skąd", "dokąd", "dlaczego", "czemu", "jaki", "jaka", "jakie",
                                    "który", "która", "które", "how", "why", "which", NULL };

/* The questions that begin with a few words. */
static const char *whenAsks[]   = { "kiedy", "od kiedy", "do kiedy", "o której", "jak długo", "od jak dawna",
                                    "którego dnia", "w jaki dzień", "w który dzień", "when", "since when",
                                    "until when", "how long", NULL };
static const char *oftenAsks[]  = { "jak często", "w jakie dni", "w które dni", "w jakie dni tygodnia",
                                    "w jaki dzień tygodnia", "how often", "on which days", NULL };
static const char *withAsks[]   = { "z kim", "with whom", NULL };
static const char *aboutAsks[]  = { "co wiesz o", "what do you know about", NULL };
static const char *knewAsks[]   = { "co wiedziałeś", "co wiedziałaś", "co było wiadomo", "what did you know", NULL };
static const char *recordAsks[] = { "co zapisano", "what was saved", "what saved", NULL };
static const char *planAsks[]   = { "jakie mam plany", "co mam w planie", "co mam w planach", "co planuję",
                                    "what are my plans", NULL };
static const char *taskAsks[]   = { "co mam do zrobienia", "co mam do załatwienia", "jakie mam sprawy",
                                    "jakie są otwarte sprawy", "what do i have to do", NULL };
static const char *habitAsks[]  = { "jakie mam nawyki", "jakie są moje nawyki", "jakie mam zwyczaje", "moje nawyki",
                                    "pokaż moje nawyki", "co robię regularnie", "what are my habits",
                                    "what habits do i have", "my habits", NULL };
static const char *habitOfAsks[] = { "jakie nawyki ma", "jakie nawyki mają", "jakie zwyczaje ma", "jakie zwyczaje mają",
                                     NULL };
static const char *profileAsks[] = { "co o mnie wiesz", "co ty o mnie wiesz", "co już o mnie wiesz",
                                     "co o mnie pamiętasz", "co pamiętasz o mnie", "pokaż mój profil", "pokaż profil",
                                     "mój profil", "what do you know about me", "show my profile", "my profile",
                                     NULL };

/* "Jaki jest Reks?" and "jak nazywa się mój brat?" ask in the same way as "co". */
static const char *howWords[]   = { "jak", NULL };
static const char *kindAsks[]   = { "jaki", "jaka", "jakie", "jacy", NULL };

/* The verbs known from the beginning. Their past forms are known too, and the others are learned, see isVerb. */
static const char *verbWords[] = {
   "jest", "jestem", "jesteś", "jesteśmy", "są", "był", "była", "było", "byli", "były", "byłem", "byłam",
   "ma", "mam", "masz", "mamy", "mają", "miał", "miała", "mieli", "miałem", "miałam",
   "lubi", "lubię", "lubisz", "lubimy", "lubią", "woli", "wolę", "kocha", "kocham",
   "mieszka", "mieszkam", "mieszkają", "pracuje", "pracuję", "pracują", "chce", "chcę", "chcą",
   "musi", "muszę", "muszą", "może", "mogę", "mogą", "umie", "umiem", "zna", "znam", "znają",
   "wie", "wiem", "wiesz", "idzie", "idę", "jedzie", "jadę", "je", "jem", "jedzą", "pije", "piję", "piją",
   "uwielbia", "uwielbiam", "uczy", "uczę", "robi", "robię", "gra", "gram", "grają", "czyta", "czytam", "boli",
   "nazywa", "nazywam", "nazywają", "kupuje", "kupuję", "kupił", "kupiła", "kupiłem", "kupiłam", "sprzedał",
   "sprzedała", "dostał", "dostała", "dostałem", "dostałam", "zgubił", "zgubiła", "zgubiłem", "zgubiłam",
   "pożyczył", "pożyczyła", "pożyczyłem", "pożyczyłam", "urodził", "urodziła", "urodziłem", "urodziłam",
   "mieszkał", "mieszkała", "mieszkałem", "mieszkałam", "pracował", "pracowała", "pracowałem", "pracowałam",
   "lubił", "lubiła", "pisze", "piszę", "śpi", "śpię", "gotuje", "gotuję", "śpiewa", "śpiewam", "pływa", "pływam",
   "biega", "biegam", "jeździ", "jeżdżę", "chodzi", "chodzę", "ogląda", "oglądam", "słucha", "słucham", "nosi",
   "noszę", "potrzebuje", "potrzebuję", "szuka", "szukam", "studiuje", "studiuję", "rozumie", "rozumiem",
   "nienawidzi", "nienawidzę", "boi", "boję", "choruje", "choruję", "leży", "leżą", "stoi", "stoją", "kosztuje",
   "waży", "zaczyna", "kończy", "używa", "używam", "trenuje", "trenuję", "prowadzi", "prowadzę", "mówi", "mówię",
   "mieszkamy", "pracujemy", "jedziemy", "idziemy", "widzi", "widzę", "słyszy", "słyszę", "pamięta", "pamiętam",
   "czuje", "czuję", "daje", "daję", "dał", "dała", "dałem", "dałam", "bierze", "biorę", "wraca", "wracam", "wstaje",
   "wstaję", "pomaga", "pomagam", "płaci", "płacę", "sprzedaje", "sprzedaję", "buduje", "buduję", "maluje", "maluję",
   "sprząta", "sprzątam", "piecze", "piekę", "hoduje", "hoduję", "pali", "palę", "zbiera", "zbieram", "wygląda",
   "wyglądam", "spotyka", "spotykam", "zapomina", "zapominam", "pada", "trwa", "działa", "działam", "dzwoni", "dzwonię",
   "rozmawia", "rozmawiam", "planuje", "planuję", "przychodzi", "przychodzę", "wychodzi", "wychodzę", "wyjeżdża",
   "wyjeżdżam", "przyjeżdża", "przyjeżdżam", "odwiedza", "odwiedzam", "odwiedzi", "odwiedzę", "spotka", "spotkam",
   "spotkamy", "zadzwoni", "zadzwonię", "wróci", "wrócę", "wrócimy", "kupi", "kupię", "kupimy", "zrobi", "zrobię",
   "zrobimy", "zapłaci", "zapłacę", "przeczyta", "przeczytam", "posprząta", "posprzątam", "ugotuje", "ugotuję",
   "naprawi", "naprawię", "wygra", "wygram", "przegra", "przegram", "wypije", "wypiję", "obejrzał", "obejrzała",
   "zepsuł", "zepsuła", "zmarł", "zmarła", "umarł", "umarła", "wziął", "wzięła", "znalazł", "znalazła", "zaczął",
   "zaczęła", "zaczęło", "zaczęły", "skończył", "zapomniał", "nauczył", "poznał", "wyszedł", "wyszła", "zachorował",
   "przeprowadził", "zmienił", "wysłał", "oddał", "zdał", "zamówił", "załatwił", "umówił",
   "zarabia", "zarabiam", "zarobi", "zarobię", "ćwiczy", "ćwiczę", "sprawdzi", "sprawdzę", "oddaje", "oddaję", "odda",
   "oddam", "odbiera", "odbieram", "odbierze", "odbiorę", "przeprowadza", "przeprowadzam", "przeprowadzi",
   "przeprowadzę", "remontuje", "remontuję", "bywa", "bywam",
   "is", "are", "am", "was", "were", "has", "have", "likes", "like", "lives", "live", "works", "work",
   "wants", "want", "prefers", "prefer", "knows", "know", "needs", "need", "went", "bought", "met", NULL };

/* The forms of these verbs do not follow the rules of rootOf. Each row is one verb, and what was done once is
 * there together with what lasts: wraca and wróciła.
 */
static const char *families[] = {
   "jest jestem jesteś są jesteśmy był była było byli były byłem byłam byliśmy byłyśmy będzie będę będą będziemy być "
   "is am are was were",
   "ma mam masz mają mamy miał miała miało mieli miały miałem miałam mieliśmy miałyśmy mieć has have had",
   "chce chcę chcą chcemy chciał chciała chcieli chciałem chciałam chcieć",
   "musi muszę muszą musimy musiał musiała musieli musiałem musiałam musieć",
   "może mogę mogą możemy mógł mogła mogli mogłem mogłam móc",
   "powinien powinna powinno powinni powinny powinienem powinnam powinniśmy powinnyśmy",
   "bywa bywam bywają bywamy bywał bywała bywali bywałem bywałam bywać",
   "wie wiem wiesz wiedzą wiemy wiedział wiedziała wiedzieli wiedziałem wiedziałam wiedzieć knows know knew",
   "umie umiem umieją umiemy umiał umiała umieli umiałem umiałam umieć",
   "rozumie rozumiem rozumieją rozumiemy rozumiał rozumiała rozumieli rozumiałem rozumiałam rozumieć",
   "idzie idę idą idziemy szedł szła szli szedłem szłam pójdzie pójdę pójdą pójdziemy poszedł poszła poszli "
   "poszedłem poszłam poszliśmy poszłyśmy iść pójść",
   "jedzie jadę jadą jedziemy jechał jechała jechali jechałem jechałam pojedzie pojadę pojadą pojedziemy pojechał "
   "pojechała pojechali pojechałem pojechałam pojechaliśmy pojechałyśmy jechać pojechać",
   "chodzi chodzę chodzą chodzimy chodził chodziła chodzili chodziły chodziłem chodziłam chodziliśmy chodziłyśmy "
   "chodzić",
   "przychodzi przychodzę przychodzą przychodził przychodziła przyjdzie przyjdę przyjdą przyjdziemy przyszedł "
   "przyszła przyszło przyszli przyszły przyszedłem przyszłam przychodzić przyjść",
   "przyjeżdża przyjeżdżam przyjeżdżają przyjedzie przyjadę przyjadą przyjedziemy przyjechał przyjechała przyjechali "
   "przyjechałem przyjechałam przyjeżdżać przyjechać",
   "wychodzi wychodzę wychodzą wyjdzie wyjdę wyjdą wyjdziemy wyszedł wyszła wyszli wyszedłem wyszłam wychodzić wyjść",
   "wyjeżdża wyjeżdżam wyjeżdżają wyjeżdżamy wyjedzie wyjadę wyjadą wyjedziemy wyjechał wyjechała wyjechali "
   "wyjechałem wyjechałam wyjeżdżać wyjechać",
   "wraca wracam wracają wracamy wracał wracała wracali wróci wrócę wrócą wrócimy wrócił wróciła wróciło wrócili "
   "wróciły wróciłem wróciłam wróciliśmy wróciłyśmy wracać wrócić",
   "spotyka spotykam spotykają spotykamy spotykał spotykała spotka spotkam spotkają spotkamy spotkał spotkała "
   "spotkali spotkałem spotkałam spotkaliśmy spotkałyśmy spotykać spotkać",
   "dzwoni dzwonię dzwonią dzwonił dzwoniła dzwonili dzwoniłem dzwoniłam zadzwoni zadzwonię zadzwonią zadzwonił "
   "zadzwoniła zadzwonili zadzwoniłem zadzwoniłam dzwonić zadzwonić",
   "zaczyna zaczynam zaczynają zaczynał zaczynała zaczynało zaczynały zacznie zacznę zaczną zaczął zaczęła zaczęło "
   "zaczęli zaczęły zacząłem zaczęłam zaczynać zacząć",
   "kończy kończę kończą kończył kończyła kończyło skończy skończę skończą skończył skończyła skończyło skończyli "
   "skończyły skończyłem skończyłam kończyć skończyć",
   "leci lecę lecą lecimy leciał leciała lecieli leciałem leciałam poleci polecę polecą polecimy poleciał poleciała "
   "polecieli poleciałem poleciałam polecieliśmy poleciałyśmy lecieć polecieć",
   "je jem jedzą jemy jadł jadła jedli jadłem jadłam zje zjem zjedzą zjemy zjadł zjadła zjedli zjadłem zjadłam "
   "jeść zjeść",
   "pisze piszę piszą piszemy pisał pisała pisali pisałem pisałam napisze napiszę napisał napisała napisali napisałem "
   "napisałam pisać napisać",
   "śpi śpię śpią śpimy spał spała spali spałem spałam spać",
   "boi boję boją boimy bał bała bałem bałam bać",
   "boli bolą bolał bolała bolało bolały boleć",
   "woli wolę wolą wolimy wolał wolała woleli wolałem wolałam woleć",
   "widzi widzę widzą widzimy widział widziała widzieli widziałem widziałam widzieć",
   "słyszy słyszę słyszą słyszał słyszała słyszeli słyszałem słyszałam słyszeć",
   "leży leżę leżą leżał leżała leżało leżeli leżały leżałem leżałam leżeć",
   "stoi stoję stoją stał stałem stałam stać",
   "siedzi siedzę siedzą siedział siedziała siedzieli siedziałem siedziałam siedzieć",
   "bierze biorę biorą brał brała brali brałem brałam brać",
   "daje daję dają dawał dawała dawali dawałem dawałam dawać",
   "wstaje wstaję wstają wstawał wstawała wstawałem wstawałam wstał wstała wstali wstałem wstałam wstawać wstać",
   "sprzedaje sprzedaję sprzedają sprzedawał sprzedawała sprzedawali sprzedawać",
   "piecze piekę pieką piekł piekła piekli piekłem piekłam piec",
   "myśli myślę myślą myślał myślała myśleli myślałem myślałam myśleć",
   "nosi noszę noszą nosimy nosił nosiła nosili nosiłem nosiłam nosić",
   "jeździ jeżdżę jeżdżą jeździmy jeździł jeździła jeździli jeździłem jeździłam jeździć",
   "czuje czuję czują czuł czuła czuli czułem czułam czuć",
   "kaszle kaszlę kaszlą kaszlał kaszlała kaszlałem kaszlałam kaszleć",
   "odbywa odbędzie odbędą odbył odbyła odbyło odbyły odbywać odbyć",
   "lives live lived", "likes like liked", "works work worked", "wants want wanted", "prefers prefer preferred",
   "needs need needed",
   "go goes went", NULL };

/* The word "to" stands for a verb only when there is no other one: Hasło to banan. */
static const char *isWords[] = { "to", NULL };

/* With one of these words it is said what someone or something is. */
static const char *beWords[] = { "jest", "jestem", "są", "jesteśmy", "is", "am", "are", NULL };

/* "Będę czytać" and "będę czytał" are one verb. */
static const char *willWords[] = { "będę", "będzie", "będą", "będziemy", NULL };

/* These verbs say nothing without an object: "Ala śpi" is a sentence and "Ala lubi" is not. */
static const char *objectVerbs[] = { "jest", "ma", "lubi", "woli", "kocha", "uwielbia", "nienawidzi", "mieszka",
                                     "nazywa", "chce", "musi", "może", "powinien", "umie", "zna", "potrzebuje", "używa",
                                     "szuka", "kosztuje", "waży", "boi", "robi", "wygląda", "likes", "lives", "wants",
                                     "needs", NULL };

/* What happens by itself is often said with the verb first: Wczoraj padał deszcz. Zepsuł się telefon. */
static const char *eventVerbs[] = { "pada", "boli", "przyjdzie", "przyjedzie", "zepsuł", "zaczyna", "zaczął", "zaczęła",
                                    "zaczęło", "zaczęły", "kończy", "skończył", "odbywa", "urodził", "zmarł", "zmarła",
                                    "umarł", "umarła", "dzwonił", "zadzwonił", "trwa", NULL };

/* When no time is given, these are about today: Boli mnie głowa. */
static const char *todayVerbs[] = { "pada", "boli", NULL };

/* "Muszę kupić mleko" is a matter that stays open until it is done. */
static const char *dutyVerbs[] = { "ma", "musi", "powinien", NULL };
static const char *anyDuties[] = { "zrobić", "załatwić", NULL };
static const char *doneWords[] = { "zrobione", "załatwione", "gotowe", "done", NULL };

/* In "co było wczoraj?" and "co robiłam wczoraj?" nothing is asked but the time and the person. */
static const char *dayWords[] = { "jest", "było", "będzie", "dzieje", "działo", "wydarzyło", "wydarzy", "zdarzyło",
                                  "zdarzy", "stało", "stanie", "is", "was", "happened", NULL };
static const char *doVerbs[]  = { "ma", "robi", "zrobi", "planuje", NULL };

/* Someone or something is usually in one place at a time, and has one name and one password. Such
 * a place begins with one of placeWords.
 */
static const char *stayWords[]  = { "mieszka", "mieszkam", "mieszkają", "mieszkamy", "pracuje", "pracuję", "pracują",
                                    "jest", "jestem", "są", "leży", "leżą", "stoi", "stoją", "lives", "live", "works",
                                    "work", "is", "am", "are", NULL };
static const char *placeWords[] = { "w", "we", "na", "pod", "przy", "u", "za", "nad", "obok", "in", "at", "on", "under",
                                    "near", NULL };
static const char *haveWords[]  = { "ma", "mam", "masz", "mają", "miał", "miała", NULL };
static const char *callWords[]  = { "nazywa", "nazywam", "nazywają", NULL };
static const char *nameWords[]  = { "nazywa się", "nazywam się", "ma na imię", "mam na imię", NULL };
static const char *codeWords[]  = { "hasło", "pin", "kod", "login", "numer", "telefon", "adres", "password", NULL };

/* These words are never a verb, and none of them can begin or end the name of someone or something. */
static const char *closedWords[] = {
   "w", "we", "z", "ze", "do", "na", "o", "od", "po", "pod", "przed", "przy", "za", "dla", "u", "bez", "nad",
   "między", "przez", "jako", "i", "a", "oraz", "ale", "że", "żeby", "bo", "albo", "lub", "więc", "gdy", "jeśli",
   "nie", "już", "jeszcze", "też", "także", "tylko", "bardzo", "zawsze", "często", "czasem", "nigdy", "zwykle",
   "mnie", "mi", "mną", "cię", "ci", "ciebie", "go", "mu", "jej", "ją", "nim", "nią", "nas", "nam", "was", "wam",
   "ich", "im", "się", "siebie", "sobie", "to", "co", "czy", "kto", "tak", "and", "or", "but", "of", "in", "at", "not",
   "does", "did", "very", "also", "always", "never", "me", "him", "them", "yes", "no", NULL };

/* Behind one of these words there is never a verb. */
static const char *nounWords[] = { "w", "we", "z", "ze", "do", "na", "o", "od", "po", "pod", "przed", "przy", "za",
                                   "dla", "u", "bez", "nad", "między", "przez", "obok", "at", "from", "for", "of",
                                   "with", NULL };

/* It is not known whom or what one of these words means. */
static const char *pronounWords[] = { "on", "ona", "ono", "oni", "one", "ten", "ta", "te", "ci", "to", "tamten",
                                      "tamta", "tamto", "he", "she", "it", "they", "this", "that", NULL };

/* "Ten pies" is known only to the one who sees it. */
static const char *showWords[] = { "ten", "ta", "te", "ci", "tamten", "tamta", "tamto", "tamte", "this", "that", NULL };

/* With one of these words it is said about a whole kind: każdy pies, wszystkie psy. */
static const char *wholeWords[] = { "każdy", "każda", "każde", "wszyscy", "wszystkie", "every", "each", "all",
                                    "everyone", "everybody", NULL };

/* And with one of these that none of it is so. "Nie" always stands behind them: żaden pies nie lubi kąpieli. */
static const char *noneWords[] = { "żaden", "żadna", "żadne", "nikt", NULL };

/* These words alone are about every person: wszyscy lubią lody, nikt nie lubi podatków. */
static const char *allWords[] = { "każdy", "wszyscy", "nikt", "everyone", "everybody", "nobody", NULL };

static const char *articleWords[] = { "a", "an", "the", NULL };
static const char *areWords[]     = { "są", "are", NULL };

/* "Mój brat" is only one, and so is everyone who is called with one of these words. */
static const char *mineWords[] = { "mój", "moja", "moje", "moim", "moją", "nasz", "nasza", "nasze", "naszym", "naszą",
                                   "my", "our", NULL };

/* With one of these words a sentence is only an assumption. */
static const char *guessWords[] = { "chyba", "pewnie", "prawdopodobnie", "maybe", "probably", "perhaps", NULL };
static const char *mayWords[]   = { "może", NULL };

/* A sentence of someone else follows one of these words: Ola mówi: kawa jest zdrowa. Mama powiedziała mi, że
 * Jan lubi jazz.
 */
static const char *sayWords[]  = { "mówi", "mówił", "mówiła", "powiedział", "powiedziała", "twierdzi", "twierdził",
                                   "twierdziła", "uważa", "pisze", "napisał", "napisała", "says", "said", "told",
                                   "wrote", NULL };
static const char *hearWords[] = { "mi", "nam", "me", "us", NULL };
static const char *thatWords[] = { "że", "iż", "that", NULL };

/* What is so now is saved without these words, because it is so from the day on which it was said. */
static const char *nowWords[] = { "teraz", "obecnie", "aktualnie", "now", NULL };

/* It is not known when it was or will be. About the past nothing more is said with these words than without them. */
static const char *vagueWords[] = { "kiedyś", "ostatnio", "niedawno", "dawno", "niedługo", "wkrótce", "recently",
                                    "soon", NULL };

/* "Jednak nie idę" changes what was said before. */
static const char *butWords[] = { "jednak", NULL };

/* "Mnie" before the verb means the same as behind it: Głowa mnie boli. */
static const char *meWords[] = { "mnie", "mi", "nas", "nam", "me", "us", NULL };

/* With whom it was: z Anną, z moją siostrą. */
static const char *withWords[]    = { "z", "ze", "with", NULL };
static const char *ownWords[]     = { "moją", "moim", "moimi", "swoją", "swoim", "swoimi", "naszą", "naszym", "naszymi",
                                      "my", "our", NULL };
static const char *companyWords[] = {
   "mamą", "tatą", "mężem", "żoną", "siostrą", "bratem", "synem", "córką", "babcią", "dziadkiem", "ciocią", "wujkiem",
   "kuzynem", "kuzynką", "rodzicami", "dziećmi", "rodziną", "przyjacielem", "przyjaciółką", "przyjaciółmi", "kolegą",
   "koleżanką", "kolegami", "koleżankami", "znajomym", "znajomą", "znajomymi", "chłopakiem", "dziewczyną", "sąsiadem",
   "sąsiadką", "partnerem", "partnerką", "narzeczonym", "narzeczoną", "szefem", "szefową", "psem", "mom", "dad",
   "mother", "father", "brother", "sister", "son", "daughter", "wife", "husband", "friend", "friends", "family", NULL };

/* These words are moved behind the others: "jutro o 10 idę do lekarza" is the same as "idę jutro do lekarza o 10". */
static const char *hourPhrases[] = { "rano", "wieczorem", "popołudniu", "po południu", "przed południem", "w południe",
                                     "w nocy", "o północy", "latem", "zimą", "wiosną", "jesienią", NULL };
static const char *atWords[]     = { "o", "at", NULL };
static const char *hourWords[]   = { "pierwszej", "drugiej", "trzeciej", "czwartej", "piątej", "szóstej", "siódmej",
                                     "ósmej", "dziewiątej", "dziesiątej", "jedenastej", "dwunastej", NULL };

static const char *andWords[] = { "i", "oraz", "and", NULL };

/* This relation joins the user with a habit, and the habit is the object: w piątki: byłam na basenie. */
static const char *habitWords[] = { "mam nawyk", "mamy nawyk", "have a habit", NULL };

/* These words are left out, because the sentence is true also without them. */
static const char *alsoWords[]    = { "też", "także", "również", "also", NULL };
static const char *veryWords[]    = { "bardzo", "really", NULL };
static const char *alreadyWords[] = { "już", NULL };

/* "A gdzie mieszka Jan?" and "a dog likes walks" begin with a word that is not needed. */
static const char *startWords[] = { "a", "an", "the", NULL };

/* These names end with "ę" also when they say who or what. Any other word with this ending is an object. */
static const char *youngWords[] = { "imię", "zwierzę", "ramię", "książę", "niemowlę", "cielę", "kurczę", "szczenię",
                                    "kocię", "prosię", "pisklę", "źrebię", "jagnię", "dziewczę", "dziecię", "plemię",
                                    "znamię", "strzemię", "siemię", "brzemię", NULL };

/* The user, when a sentence has no other person: Lubię herbatę. Mamy kota. */
#define MYSELF "Ja"
#define OURSELVES "My"

static const char *ownNames[] = { MYSELF, OURSELVES, "I", "We", NULL };

static xBool among( const char *word, const char *words[] )
{
   for( int i = 0; words[ i ] != NULL; ++i )
      if( adg_compare_text( word, words[ i ] ) == 0 )
         return T;

   return F;
}

/* T is returned when the first word of the text is on the list. */
static xBool beginsWith( const char *text, const char *words[] )
{
   char first[ 64 ];

   cutText( first, sizeof( first ), text, strcspn( text, " " ) );

   return among( first, words );
}

/* A word in quotes is a name, and no other meaning is looked for in it. */
static xBool isOf( const Word *word, const char *words[] )
{
   return !word->quoted && among( word->text, words );
}

/* "Co mam dziś?" is asked about everything that is the matter of the user. */
static xBool isMyself( const char *subject )
{
   return adg_compare_text( subject, MYSELF ) == 0 || adg_compare_text( subject, "I" ) == 0;
}

static xBool isSpace( char c )
{
   return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static xBool endsWith( const char *text, const char *end )
{
   size_t length = strlen( text );
   size_t size   = strlen( end );

   return length >= size && strcmp( text + length - size, end ) == 0;
}

/* The spaces and the marks at the end of a sentence are cut off. T is returned
 * when there was a question mark among them.
 */
static xBool cutEnd( char *text )
{
   size_t length   = strlen( text );
   xBool  question = F;

   while( length > 0 && ( isSpace( text[ length - 1 ] ) || strchr( ".!?", text[ length - 1 ] ) != NULL ) )
      if( text[ --length ] == '?' )
         question = T;
   text[ length ] = 0;

   return question;
}

/* The text is cut into words in place. The number of words is returned, or -1
 * when there are too many or when a quote is not closed.
 */
static int cutWords( char *text, Word words[ WORDS ] )
{
   int count = 0;

   for( ;; )
   {
      xBool quoted;

      while( isSpace( *text ) )
         ++text;
      if( *text == 0 )
         return count;
      if( count == WORDS )
         return -1;

      quoted = *text == '"';
      if( quoted )
         ++text;
      words[ count ].text     = text;
      words[ count++ ].quoted = quoted;

      if( quoted )
         while( *text != 0 && !( *text == '"' && ( text[ 1 ] == 0 || isSpace( text[ 1 ] ) ) ) )
            ++text;
      else
         while( *text != 0 && !isSpace( *text ) )
            ++text;

      if( *text == 0 )
         return IIF( quoted, -1, count );
      *text++ = 0;
   }
}

static void removeWords( Word *words, int *count, int at, int number )
{
   *count -= number;
   memmove( words + at, words + at + number, ( size_t )( *count - at ) * sizeof( Word ) );
}

/* The words are written one after another at the place to, which is moved behind them. */
static char *joinWords( char **to, const Word *words, int from, int until )
{
   char *start = *to;

   for( int i = from; i < until; ++i )
   {
      const size_t length = strlen( words[ i ].text );

      if( i > from )
         *( *to )++ = ' ';
      memcpy( *to, words[ i ].text, length );
      *to += length;
   }
   *( *to )++ = 0;

   return start;
}

static void sentenceFree( Sentence *sentence )
{
   free( sentence->text );
   *sentence = ( Sentence )NO_SENTENCE;
}

/* The longest of the phrases with which the words begin is looked for. The number of its words is
 * returned, or 0 when there is none.
 */
static int startsWith( const Word *words, int count, const char *phrases[] )
{
   int longest = 0;

   for( int i = 0; phrases[ i ] != NULL; ++i )
   {
      const char *rest = phrases[ i ];
      char        one[ 32 ];
      int         size = 0;

      while( *rest != 0 && size < count )
      {
         const size_t length = strcspn( rest, " " );

         cutText( one, sizeof( one ), rest, length );
         if( words[ size ].quoted || adg_compare_text( words[ size ].text, one ) != 0 )
            break;
         rest += length + IIF( rest[ length ] == ' ', 1, 0 );
         ++size;
      }
      if( *rest == 0 && size > longest )
         longest = size;
   }

   return longest;
}

static xBool isDigit( char c )
{
   return c >= '0' && c <= '9';
}

/* T is returned when the word begins with a capital letter, as a name does. */
static xBool isCapital( const char *text )
{
   static const char *letters[] = { "Ą", "Ć", "Ę", "Ł", "Ń", "Ó", "Ś", "Ź", "Ż", NULL };

   for( int i = 0; letters[ i ] != NULL; ++i )
      if( strncmp( text, letters[ i ], strlen( letters[ i ] ) ) == 0 )
         return T;

   return *text >= 'A' && *text <= 'Z';
}

/* The first letter is made small, also a Polish one. */
static void makeSmall( char *text )
{
   unsigned char *c    = ( unsigned char * )text;
   unsigned char  next = IIF( *c != 0, c[ 1 ], 0 );

   if( *c >= 'A' && *c <= 'Z' )
      *c |= 32;
   else if( ( *c == 0xC4 && ( next == 0x84 || next == 0x86 || next == 0x98 ) ) ||
            ( *c == 0xC5 && ( next == 0x81 || next == 0x83 || next == 0x9A || next == 0xB9 || next == 0xBB ) ) )
      c[ 1 ] = ( unsigned char )( next + 1 );
   else if( *c == 0xC3 && next == 0x93 )
      c[ 1 ] = 0xB3;
}

/* All the letters are made small. */
static void makeLower( char *text )
{
   for( ; *text != 0; ++text )
      makeSmall( text );
}

/* ---------------------------------------------------------------------------------------------
   Verbs
   --------------------------------------------------------------------------------------------- */

/* The endings of the verbs and what is put in their place: mieszkają and mieszkałam give "mieszka",
 * and pracuję gives "pracowa", as pracowałam does. The first one that fits is taken.
 */
static const char *verbEnds[][ 2 ] = {
   { "liśmy", "" }, { "łyśmy", "" }, { "liście", "" }, { "łyście", "" }, { "łem", "" }, { "łam", "" }, { "łeś", "" },
   { "łaś", "" }, { "ła", "" }, { "ło", "" }, { "ły", "" }, { "li", "" }, { "ł", "" }, { "ć", "" },
   { "ujemy", "owa" }, { "ujesz", "owa" }, { "uje", "owa" }, { "uję", "owa" }, { "ują", "owa" },
   { "yjemy", "y" }, { "yjesz", "y" }, { "yje", "y" }, { "yję", "y" }, { "yją", "y" },
   { "ijemy", "i" }, { "ijesz", "i" }, { "ije", "i" }, { "iję", "i" }, { "iją", "i" },
   { "amy", "a" }, { "asz", "a" }, { "ają", "a" }, { "am", "a" }, { "a", "a" },
   { "imy", "i" }, { "isz", "i" }, { "ią", "i" }, { "ię", "i" }, { "i", "i" },
   { "ymy", "y" }, { "ysz", "y" }, { "ą", "y" }, { "ę", "y" }, { "y", "y" } };

/* "Kupione" and "umyte" say that it is done. */
static const char *doneEnds[][ 2 ] = {
   { "ione", "i" }, { "iony", "i" }, { "iona", "i" }, { "one", "i" }, { "ony", "i" }, { "ona", "i" },
   { "ane", "a" }, { "any", "a" }, { "ana", "a" }, { "yte", "y" }, { "yty", "y" }, { "yta", "y" },
   { "ite", "i" }, { "ity", "i" }, { "ita", "i" } };

/* The row of families with the given form, or -1. */
static int familyOf( const char *word )
{
   char form[ 32 ];

   for( int i = 0; families[ i ] != NULL; ++i )
      for( const char *at = families[ i ]; *at != 0; at += strspn( at, " " ) )
      {
         const size_t size = strcspn( at, " " );

         cutText( form, sizeof( form ), at, size );
         if( adg_compare_text( form, word ) == 0 )
            return i;
         at += size;
      }

   return -1;
}

/* The verb itself is copied from a relation, which can be also "uczy się", "ma na imię" or "będę się uczyć".
 * The rest of the relation is returned.
 */
static const char *verbOf( const char *relation, char *verb, size_t size )
{
   const size_t first = strcspn( relation, " " );
   const char  *last  = strrchr( relation, ' ' );

   cutText( verb, size, relation, first );
   if( last == NULL || !among( verb, willWords ) )
      return relation + first;
   cutText( verb, size, last + 1, strlen( last + 1 ) );

   return IIF( strstr( relation, " się " ) != NULL, " się", "" );
}

/* After "żaden" the word "nie" is a part of the relation, see takeNone. */
static const char *verbIn( const char *relation )
{
   return relation + IIF( strncmp( relation, "nie ", 4 ) == 0, 4, 0 );
}

/* T is returned when the verb tells about the past: mieszkała, byłem, kupili. */
static xBool isPast( const char *relation )
{
   static const char *ends[]     = { "ł", "ła", "ło", "ły", "łem", "łam", "łeś", "łaś", "liśmy", "łyśmy", "liście",
                                     "łyście", "li", "ed", NULL };
   static const char *pastWords[] = { "was", "were", "had", "knew", "went", "bought", "met", NULL };
   static const char *otherWords[] = { "woli", "boli", "pali", "myśli", "chwali", "działa", "działam", "woła", "wołam",
                                       "wysyła", "wysyłam", "powinien", "need", NULL };
   char               verb[ 64 ];

   cutText( verb, sizeof( verb ), relation, strcspn( relation, " " ) );
   if( among( verb, otherWords ) )
      return F;
   for( int i = 0; ends[ i ] != NULL; ++i )
      if( endsWith( verb, ends[ i ] ) && strlen( verb ) > strlen( ends[ i ] ) + 1 )
         return T;

   return among( verb, pastWords );
}

/* "Kupić" says what to do, and "pamięć" and "miłość" are things. */
static xBool isInfinitive( const char *word )
{
   static const char *others[] = { "móc", "pomóc", "biec", "piec", "upiec", NULL };
   static const char *things[] = { "nić", "sieć", "śmierć", "płeć", "kapeć", "łokieć", "paznokieć", "liść", "treść",
                                   "cześć", "sześć", "żółć", NULL };

   return among( word, others ) || ( endsWith( word, "ć" ) && strlen( word ) > 3 && !endsWith( word, "ość" ) &&
                                     !endsWith( word, "ęć" ) && !endsWith( word, "ęść" ) && !among( word, things ) );
}

static xBool cutRoot( const char *verb, const char *ends[][ 2 ], size_t count, char *root, size_t size )
{
   static const char *vowels[] = { "a", "e", "i", "o", "u", "y", "ą", "ę", "ó", NULL };
   const size_t       length   = strlen( verb );

   for( size_t i = 0; i < count; ++i )
   {
      const size_t end   = strlen( ends[ i ][ 0 ] );
      xBool        vowel = *ends[ i ][ 1 ] != 0;
      size_t       left;

      /* "Pali" is not about the past, and in "Wisła" no vowel stands before the ending. */
      if( length <= end + 1 || !endsWith( verb, ends[ i ][ 0 ] ) ||
          ( strcmp( ends[ i ][ 0 ], "li" ) == 0 && !isPast( verb ) ) )
         continue;
      cutText( root, size, verb, length - end );
      for( int j = 0; vowels[ j ] != NULL; ++j )
         vowel = vowel || endsWith( root, vowels[ j ] );
      if( !vowel )
         return F;
      left = strlen( root );
      snprintf( root + left, size - left, "%s", ends[ i ][ 1 ] );
      left = strlen( root );
      if( left > 1 && ( root[ left - 1 ] == 'i' || root[ left - 1 ] == 'y' ) )
         root[ left - 1 ] = 0;
      return T;
   }

   return F;
}

/* What is common to all the forms of a verb is put in root. F is returned when the word does not look
 * like a verb.
 */
static xBool rootOf( const char *verb, char *root, size_t size )
{
   const int row = familyOf( verb );

   if( row >= 0 )
      snprintf( root, size, "%d", row );

   return row >= 0 || cutRoot( verb, verbEnds, sizeof( verbEnds ) / sizeof( *verbEnds ), root, size );
}

/* T is returned for two forms of one verb, whoever and whenever it is about: mieszkam and mieszkała. */
static xBool isSameVerb( const AdgMemory *memory, const char *first, const char *second )
{
   char        verb[ 64 ], other[ 64 ];
   char        root[ 80 ], another[ 80 ];
   const char *rest, *end;

   if( adg_same( memory, first, second ) )
      return T;
   rest = verbOf( first, verb, sizeof( verb ) );
   end  = verbOf( second, other, sizeof( other ) );

   return adg_compare_text( rest, end ) == 0 && rootOf( verb, root, sizeof( root ) ) &&
          rootOf( other, another, sizeof( another ) ) && adg_compare_text( root, another ) == 0;
}

/* The word "się" does not matter here: zepsuł się, zaczyna się. */
static xBool isFormOf( const AdgMemory *memory, const char *relation, const char *verbs[] )
{
   char verb[ 64 ];

   verbOf( relation, verb, sizeof( verb ) );
   for( int i = 0; verbs[ i ] != NULL; ++i )
      if( isSameVerb( memory, verb, verbs[ i ] ) )
         return T;

   return F;
}

/* "Muszę kupić mleko" is a matter that stays open until it is done, and so is "I need to buy milk". */
static xBool isDuty( const AdgMemory *memory, const AdgExperience *one )
{
   static const char *needWords[] = { "need", "have", NULL };
   char               first[ 64 ];

   cutText( first, sizeof( first ), one->object, strcspn( one->object, " " ) );
   if( among( one->relation, needWords ) )
      return adg_compare_text( first, "to" ) == 0;

   return isInfinitive( first ) && !isPast( one->relation ) && isFormOf( memory, one->relation, dutyVerbs );
}

/* "Była", "jestem" and "będzie" are forms of one verb. */
static xBool isBeing( const AdgMemory *memory, const char *relation )
{
   return isSameVerb( memory, relation, beWords[ 0 ] );
}

static int countRecords( const AdgMemory *memory, const char *subject, const char *relation )
{
   const AdgExperience *item  = NULL;
   int                  count = 0;

   while( ( item = adg_find( memory, item, subject, relation, NULL ) ) != NULL )
      ++count;

   return count;
}

/* T is returned when another form of the same verb is known. */
static xBool isKnownForm( const AdgMemory *memory, const char *verb )
{
   const AdgExperience *item = NULL;
   char                 root[ 80 ], another[ 80 ];
   char                 known[ 64 ];

   if( !rootOf( verb, root, sizeof( root ) ) )
      return F;
   for( int i = 0; verbWords[ i ] != NULL; ++i )
      if( rootOf( verbWords[ i ], another, sizeof( another ) ) && adg_compare_text( root, another ) == 0 )
         return T;
   while( ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
   {
      /* All the forms have the same first letter, and large and small ones differ only in this bit. */
      if( ( item->relation[ 0 ] | 32 ) != ( verb[ 0 ] | 32 ) )
         continue;
      verbOf( item->relation, known, sizeof( known ) );
      if( rootOf( known, another, sizeof( another ) ) && adg_compare_text( root, another ) == 0 )
         return T;
   }

   return F;
}

/* A verb is learned from the memory: every relation kept there is a verb. A word that
 * is a subject as often got there by mistake and is left out. When one form is known, its
 * past forms are known too.
 */
static xBool isVerb( const AdgMemory *memory, const Word *word )
{
   char reflexive[ 256 ];
   int  count;

   if( isOf( word, verbWords ) || ( !word->quoted && familyOf( word->text ) >= 0 && !isInfinitive( word->text ) ) ||
       ( !word->quoted && ( endsWith( word->text, "uję" ) || endsWith( word->text, "ujemy" ) ) ) )
      return T;
   if( *word->text == 0 || isOf( word, closedWords ) )
      return F;

   snprintf( reflexive, sizeof( reflexive ), "%s %s", word->text, selfWords[ 0 ] );
   count = countRecords( memory, NULL, word->text ) + countRecords( memory, NULL, reflexive );
   if( count > 0 && count > countRecords( memory, word->text, NULL ) )
      return T;

   return !word->quoted && isPast( word->text ) &&
          ( endsWith( word->text, "łam" ) || isKnownForm( memory, word->text ) );
}

/* "Lubię" and "mam" say about the user. */
static xBool isFirstPerson( const char *verb )
{
   return endsWith( verb, "ę" ) || endsWith( verb, "am" ) || endsWith( verb, "em" );
}

/* "Mamy" and "mieszkamy" say about the user and somebody else. */
static xBool isFirstPlural( const char *verb )
{
   return endsWith( verb, "my" );
}

/* In "zadzwonię do mamy" the last word is not a verb, because of the one before it. */
static xBool isVerbAt( const AdgMemory *memory, const Word *words, int at )
{
   return !( at > 0 && isOf( &words[ at - 1 ], nounWords ) ) && isVerb( memory, &words[ at ] );
}

/* The place of the verb is returned, or -1 when there is none, and -2 when there are two. */
static int findVerb( const AdgMemory *memory, const Word *words, int count, const char *verb )
{
   static const char *before[] = { MYSELF, "nie", "się", "już", "jednak", NULL };
   int                at       = -1;

   for( int i = 0; i < count; ++i )
   {
      if( !IIF( verb != NULL, adg_compare_text( words[ i ].text, IIF( verb != NULL, verb, "" ) ) == 0,
                isVerbAt( memory, words, i ) ) )
         continue;
      if( at >= 0 && !( isOf( &words[ at ], willWords ) && at + 1 == i ) )
         return -2;
      at = IIF( at < 0, i, at );
   }

   /* "Naprawiłem" is a verb at the beginning, and "stołem" is not one in another place. */
   for( int i = 0; i < count && at < 0; ++i )
      if( !words[ i ].quoted && endsWith( words[ i ].text, "łem" ) && ( i == 0 || isOf( &words[ i - 1 ], before ) ) )
         at = i;
   for( int i = 1; i + 1 < count && at < 0; ++i )
      if( isOf( &words[ i ], isWords ) )
         at = i;

   return at;
}

/* ---------------------------------------------------------------------------------------------
   Names
   --------------------------------------------------------------------------------------------- */

/* The endings of one name: who, with whom, many, and with many. Pies, psem, psy and psami begin with the same letters
 * and end as in one row. These are the forms in which it is said what somebody is. Any other form, and a name that is
 * in no row, is asked about, see askSame.
 */
static const char *nameEnds[][ 4 ] = {
   { "", "em", "y", "ami" }, { "", "em", "e", "ami" }, { "", "em", "owie", "ami" }, { "", "ą", "y", "ami" },
   { "", "ą", "e", "ami" }, { "a", "ą", "y", "ami" }, { "a", "ą", "i", "ami" }, { "a", "ą", "e", "ami" },
   { "a", "ą", "owie", "ami" }, { "k", "kiem", "ki", "kami" }, { "k", "kiem", "cy", "kami" },
   { "g", "giem", "gi", "gami" }, { "g", "giem", "gowie", "gami" }, { "g", "giem", "dzy", "gami" },
   { "ek", "kiem", "ki", "kami" }, { "ek", "kiem", "kowie", "kami" }, { "r", "rem", "rzy", "rami" },
   { "t", "tem", "ci", "tami" }, { "iad", "iadem", "iedzi", "iadami" }, { "z", "zem", "zi", "zami" },
   { "s", "sem", "si", "sami" }, { "ch", "chem", "si", "chami" }, { "yn", "ynem", "yni", "ynami" },
   { "op", "opem", "opi", "opami" }, { "in", "inem", "ie", "ami" }, { "ń", "niem", "nie", "ńmi" },
   { "ń", "niem", "nie", "niami" }, { "eń", "niem", "niowie", "niami" }, { "ś", "siem", "sie", "siami" },
   { "ść", "ściem", "ście", "śćmi" }, { "ć", "ciem", "cie", "ciami" }, { "ź", "ziem", "zie", "ziami" },
   { "p", "piem", "pie", "piami" }, { "aw", "awiem", "awie", "awiami" }, { "iec", "cem", "cy", "cami" },
   { "ciec", "cem", "cowie", "cami" }, { "ies", "sem", "sy", "sami" }, { "ew", "wem", "wy", "wami" },
   { "eł", "łem", "ły", "łami" }, { "eł", "łem", "łowie", "łami" }, { "rzeł", "rłem", "rły", "rłami" },
   { "sioł", "słem", "sły", "słami" }, { "ół", "ołem", "oły", "ołami" }, { "ód", "odem", "ody", "odami" },
   { "óz", "ozem", "ozy", "ozami" }, { "óż", "ożem", "oże", "ożami" }, { "ój", "ojem", "oje", "ojami" },
   { "óg", "ogiem", "ogi", "ogami" }, { "ąż", "ężem", "ęże", "ężami" }, { "ąż", "ężem", "ężowie", "ężami" },
   { "ąb", "ębem", "ęby", "ębami" }, { "ąb", "ębiem", "ębie", "ębiami" }, { "siądz", "siędzem", "sięża", "siężmi" },
   { "ga", "gą", "dzy", "gami" }, { "ta", "tą", "ci", "tami" }, { "sta", "stą", "ści", "stami" },
   { "zna", "zną", "źni", "znami" }, { "i", "ią", "ie", "iami" }, { "ść", "ścią", "ści", "ściami" },
   { "ść", "ścią", "ści", "śćmi" }, { "ś", "sią", "si", "siami" }, { "ieś", "sią", "sie", "siami" },
   { "o", "em", "a", "ami" }, { "o", "iem", "a", "ami" }, { "e", "em", "a", "ami" }, { "ę", "ęciem", "ęta", "ętami" },
   { "um", "um", "a", "ami" }, { "cko", "ckiem", "ci", "ćmi" }, { "brat", "bratem", "bracia", "braćmi" },
   { "przyjaciel", "przyjacielem", "przyjaciele", "przyjaciółmi" }, { "człowiek", "człowiekiem", "ludzie", "ludźmi" },

   /* Chory, wysoki, znajoma and duże. */
   { "y", "ym", "i", "ymi" }, { "y", "ym", "e", "ymi" }, { "ry", "rym", "rzy", "rymi" }, { "i", "im", "ie", "imi" },
   { "ki", "kim", "cy", "kimi" }, { "a", "ą", "e", "ymi" }, { "a", "ą", "ie", "imi" }, { "e", "ym", "e", "ymi" },
   { "ie", "im", "ie", "imi" },

   { "", "", "s", "s" }, { "", "", "es", "es" }, { "y", "y", "ies", "ies" }, { "f", "f", "ves", "ves" },
   { "man", "man", "men", "men" }, { "child", "child", "children", "children" },
   { "person", "person", "people", "people" } };

/* The same word about him, about her and about it: zajęty, zajęta, zajęte. */
static const char *genderEnds[][ 4 ] = { { "y", "a", "e", "i" }, { "i", "a", "ie", "y" }, { "i", "ia", "ie", "i" } };

/* T is returned when both words have the same beginning, and their ends are in one row. */
static xBool isSameEnding( const char *first, const char *second, const char *ends[][ 4 ], size_t count )
{
   const size_t length = strlen( first );
   size_t       common = 0;

   while( first[ common ] != 0 && first[ common ] == second[ common ] )
      ++common;
   for( size_t i = 0; i < count; ++i )
      for( int j = 0; j < 4; ++j )
      {
         const size_t size = strlen( ends[ i ][ j ] );
         const size_t left = length - size;

         /* A whole word stands in a row only when it is longer than an ending: man, men. */
         if( size > length || left > common || ( left == 0 && strlen( ends[ i ][ 0 ] ) < 3 ) ||
             strcmp( first + left, ends[ i ][ j ] ) != 0 )
            continue;
         for( int k = 0; k < 4; ++k )
            if( strcmp( second + left, ends[ i ][ k ] ) == 0 )
               return T;
      }

   return F;
}

/* The next word of a phrase is copied in small letters, and the place behind it is returned. */
static const char *nextWord( const char *phrase, char *word, size_t size )
{
   const size_t length = strcspn( phrase, " " );

   cutText( word, size, phrase, length );
   makeLower( word );

   return phrase + length + strspn( phrase + length, " " );
}

/* T is returned for two forms of one name: pies and psem, mój brat and moim bratem. With gender it can be also said
 * about him and about her: zajęty and zajęta.
 */
static xBool isSameName( const AdgMemory *memory, const char *first, const char *second, xBool gender )
{
   char  one[ 64 ], other[ 64 ];
   xBool same = T;

   if( adg_same( memory, first, second ) )
      return T;

   /* Every form begins with the same letter, only "ludzie" does not. Most of the names differ here already. */
   if( ( *first | 32 ) != ( *second | 32 ) && strncmp( first, "ludz", 4 ) != 0 && strncmp( second, "ludz", 4 ) != 0 &&
       strncmp( first, "Ludz", 4 ) != 0 && strncmp( second, "Ludz", 4 ) != 0 )
      return F;
   while( same && *first != 0 && *second != 0 )
   {
      first  = nextWord( first, one, sizeof( one ) );
      second = nextWord( second, other, sizeof( other ) );
      same   = strcmp( one, other ) == 0 ||
             ( among( one, mineWords ) && among( other, mineWords ) && *one == *other ) ||
             isSameEnding( one, other, nameEnds, sizeof( nameEnds ) / sizeof( *nameEnds ) ) ||
             ( gender && isSameEnding( one, other, genderEnds, sizeof( genderEnds ) / sizeof( *genderEnds ) ) );
   }

   return same && *first == 0 && *second == 0;
}

/* The rest of a phrase after its first word. */
static const char *afterWord( const char *phrase )
{
   const size_t size = strcspn( phrase, " " );

   return phrase + size + strspn( phrase + size, " " );
}

/* T is returned when all of a kind are meant: każdy pies, żaden pies, wszyscy. */
static xBool isWhole( const char *subject )
{
   return beginsWith( subject, wholeWords ) || beginsWith( subject, noneWords ) || among( subject, allWords );
}

/* The name alone: pies in "każdy pies", and dog in "a dog". "Wszyscy" has none. */
static const char *nameOf( const char *subject )
{
   return IIF( isWhole( subject ) || beginsWith( subject, articleWords ), afterWord( subject ), subject );
}

/* Który lekarz is 0, która lekarka is 1 and które dziecko is 2. The name is not "z lekarzem" but "lekarz". */
static int genderOf( const char *name )
{
   static const char *his[]     = { "kolega", "mężczyzna", "tata", "poeta", "sędzia", "atleta", "wojewoda", "starosta",
                                    "gaduła", "hrabia", NULL };
   static const char *hisEnds[] = { "ysta", "ista", "wca", "dca", "rca", "ńca", "jca", "nauta", "arcza", NULL };
   static const char *others[]  = { "lista", "owca", "tarcza", NULL };
   static const char *her[]     = { "pani", "mysz", "noc", "rzecz", "gęś", "wieś", "twarz", "sól", "krew", "myśl",
                                    "broń", "łódź", "dłoń", "pieśń", "jesień", "powieść", "część", NULL };
   static const char *itsEnds[] = { "o", "e", "ę", "um", NULL };
   char               word[ 64 ];
   xBool              him;
   xBool              it        = F;

   nextWord( name, word, sizeof( word ) );
   him = among( word, his );
   for( int i = 0; hisEnds[ i ] != NULL; ++i )
      him = him || ( endsWith( word, hisEnds[ i ] ) && !among( word, others ) );
   if( him )
      return 0;
   if( endsWith( word, "a" ) || endsWith( word, "yni" ) || among( word, her ) ||
       ( endsWith( word, "ość" ) && strcmp( word, "gość" ) != 0 ) )
      return 1;

   for( int i = 0; itsEnds[ i ] != NULL; ++i )
      it = it || endsWith( word, itsEnds[ i ] );

   return IIF( it, 2, 0 );
}

/* ---------------------------------------------------------------------------------------------
   Times
   --------------------------------------------------------------------------------------------- */

#define FORMS 9

static const char *weekdays[ 7 ][ FORMS ] = { { "poniedziałek", "poniedziałku", "monday", NULL },
                                              { "wtorek", "wtorku", "tuesday", NULL },
                                              { "środę", "środy", "środa", "wednesday", NULL },
                                              { "czwartek", "czwartku", "thursday", NULL },
                                              { "piątek", "piątku", "friday", NULL },
                                              { "sobotę", "soboty", "sobota", "saturday", NULL },
                                              { "niedzielę", "niedzieli", "niedziela", "sunday", NULL } };

static const char *months[ 12 ][ FORMS ] = { { "stycznia", "styczniu", "styczeń", "january", NULL },
                                             { "lutego", "lutym", "luty", "february", NULL },
                                             { "marca", "marcu", "marzec", "march", NULL },
                                             { "kwietnia", "kwietniu", "kwiecień", "april", NULL },
                                             { "maja", "maju", "maj", "may", NULL },
                                             { "czerwca", "czerwcu", "czerwiec", "june", NULL },
                                             { "lipca", "lipcu", "lipiec", "july", NULL },
                                             { "sierpnia", "sierpniu", "sierpień", "august", NULL },
                                             { "września", "wrześniu", "wrzesień", "september", NULL },
                                             { "października", "październiku", "październik", "october", NULL },
                                             { "listopada", "listopadzie", "listopad", "november", NULL },
                                             { "grudnia", "grudniu", "grudzień", "december", NULL } };

/* The one in the middle is today. */
static const char *nearDays[ 5 ][ FORMS ] = { { "przedwczoraj", NULL },
                                              { "wczoraj", "yesterday", NULL },
                                              { "dziś", "dzisiaj", "zaraz", "today", NULL },
                                              { "jutro", "jutra", "tomorrow", NULL },
                                              { "pojutrze", "pojutrza", NULL } };

enum
{
   UNIT_HOUR, /* or less */
   UNIT_DAY,
   UNIT_WEEK,
   UNIT_MONTH,
   UNIT_YEAR,
   UNITS
};

static const char *units[ UNITS ][ FORMS ] = {
   { "godzinę", "godziny", "godzin", "minutę", "minuty", "minut", "chwilę", "chwili", NULL },
   { "dzień", "dni", "dnia", "day", "days", NULL },
   { "tydzień", "tygodnie", "tygodni", "tygodnia", "tygodniu", "tygodniach", "week", "weeks", NULL },
   { "miesiąc", "miesiące", "miesięcy", "miesiąca", "miesiącu", "miesiącach", "month", "months", NULL },
   { "rok", "lata", "lat", "roku", "latach", "year", "years", NULL } };

static const char *numbers[ 10 ][ FORMS ] = { { "jeden", "jednego", "a", "one", NULL },
                                              { "dwa", "dwie", "dwóch", "two", NULL },
                                              { "trzy", "trzech", "three", NULL },
                                              { "cztery", "czterech", "four", NULL },
                                              { "pięć", "pięciu", "five", NULL },
                                              { "sześć", "sześciu", "six", NULL },
                                              { "siedem", "siedmiu", "seven", NULL },
                                              { "osiem", "ośmiu", "eight", NULL },
                                              { "dziewięć", "dziewięciu", "nine", NULL },
                                              { "dziesięć", "dziesięciu", NULL } };

static const char *yearWords[]  = { "roku", "rok", "r", NULL };
static const char *sinceWords[] = { "od", "since", "from", NULL };
static const char *untilWords[] = { "do", "until", "till", NULL };
static const char *onWords[]    = { "w", "we", "na", "on", "in", NULL };
static const char *afterWords[] = { "za", NULL };
static const char *agoWords[]   = { "temu", "ago", NULL };
static const char *edgeWords[]  = { "początku", "końca", NULL };
static const char *someWords[]  = { "kilka", "kilku", "parę", "paru", "few", NULL };
static const char *nearWords[]  = { "po", "przed", "około", "koło", "między", "before", "after", "about", NULL };
static const char *endWords[]   = { "weekend", "weekendu", NULL };
static const char *lastWords[]  = { "zeszły", "zeszłą", "zeszłym", "zeszłego", "zeszłej", "ubiegły", "ubiegłą",
                                    "ubiegłym", "ubiegłego", "ubiegłej", "ostatni", "ostatnią", "ostatnim",
                                    "poprzedni", "poprzednim", "last", NULL };
static const char *nextWords[]  = { "przyszły", "przyszłą", "przyszłym", "przyszłego", "przyszłej", "następny",
                                    "następną", "następnym", "następnego", "next", NULL };
static const char *thisWords[]  = { "ten", "tę", "tą", "tym", "tego", "tej", "najbliższy", "najbliższą", "najbliższym",
                                    "this", NULL };

/* What comes back every year: "urodziny Oli są 14 maja" is about every year and not about the next one. */
static const char *yearlyWords[] = { "urodziny", "urodzin", "imieniny", "imienin", "rocznica", "rocznicę", "rocznicy",
                                     "święto", "święta", "birthday", "anniversary", NULL };
static const char *bornWords[]   = { "urodził", "urodziła", "urodziłem", "urodziłam", "born", NULL };

/* A time read from a few words. Only a weekend has two different days here. */
typedef struct
{
   char from[ ADG_DAY_BYTES ];
   char until[ ADG_DAY_BYTES ];
} Span;

static int64_t todayOf( void )
{
   return adg_day_of( ( int64_t )time( NULL ) );
}

static int rowOf( const Word *word, const char *rows[][ FORMS ], int count )
{
   for( int i = 0; i < count; ++i )
      if( isOf( word, rows[ i ] ) )
         return i;

   return -1;
}

/* "3" and "trzy". When it is not a number, 0 is returned. */
static int numberOf( const Word *word )
{
   const size_t size = strspn( word->text, "0123456789" );

   if( !word->quoted && size > 0 && size < 5 && word->text[ size ] == 0 )
      return atoi( word->text );

   return rowOf( word, numbers, 10 ) + 1;
}

/* A time is written as in the memory. The day, or the day and the month, can be 0. F is returned when
 * there is no such time.
 */
static xBool writeDate( char to[ ADG_DAY_BYTES ], int year, int month, int day )
{
   char    text[ 40 ];
   int64_t first;
   int64_t last;

   if( day > 0 )
      snprintf( text, sizeof( text ), "%04d-%02d-%02d", year, month, day );
   else if( month > 0 )
      snprintf( text, sizeof( text ), "%04d-%02d", year, month );
   else
      snprintf( text, sizeof( text ), "%04d", year );
   if( strlen( text ) >= ADG_DAY_BYTES || !adg_days( text, &first, &last ) )
      return F;
   strcpy( to, text );

   return T;
}

/* "14 maja" without a year is the next one after the day base, or the last one before it when side is less
 * than 0. The day itself, or its month, counts in both cases.
 */
static xBool writeNearest( char to[ ADG_DAY_BYTES ], int64_t base, int month, int day, int side )
{
   char    text[ ADG_DAY_BYTES ];
   int64_t first;
   int64_t last;

   adg_day_text( base, text );

   /* February 29 is found within 8 years. */
   for( int i = 0; i <= 8; ++i )
      if( writeDate( to, atoi( text ) + IIF( side < 0, -i, i ), month, day ) && adg_days( to, &first, &last ) &&
          IIF( side < 0, first <= base, last >= base ) )
         return T;

   return F;
}

/* The day, the week, the month or the year that is so many units away from today. */
static xBool writeUnit( char to[ ADG_DAY_BYTES ], int unit, int move )
{
   const int64_t day      = todayOf() + IIF( unit == UNIT_WEEK, 7 * move, IIF( unit == UNIT_DAY, move, 0 ) );
   const int64_t thursday = day - ( day + 3 ) % 7 + 3; /* a week belongs to the year of its Thursday */
   char          text[ 40 ];
   int64_t       first;
   int64_t       last;
   int           month;

   adg_day_text( IIF( unit == UNIT_WEEK, thursday, day ), to );
   month = atoi( to ) * 12 + atoi( to + 5 ) - 1 + IIF( unit == UNIT_MONTH, move, 12 * move );
   if( unit == UNIT_MONTH || unit == UNIT_YEAR )
      return month > 0 && writeDate( to, month / 12, IIF( unit == UNIT_MONTH, month % 12 + 1, 0 ), 0 );
   if( unit == UNIT_WEEK )
   {
      to[ 4 ] = 0;
      adg_days( to, &first, &last );
      snprintf( text, sizeof( text ), "%s-W%02d", to, ( int )( ( thursday - first ) / 7 + 1 ) );
      cutText( to, ADG_DAY_BYTES, text, strlen( text ) );
   }

   return T;
}

/* "2027" and "2027 roku". The number of these words is returned, or 0. */
static int readYear( const Word *words, int count, int at, int *year )
{
   if( at >= count || words[ at ].quoted || strlen( words[ at ].text ) != 4 ||
       strspn( words[ at ].text, "0123456789" ) != 4 || words[ at ].text[ 0 ] == '0' )
      return 0;
   *year = atoi( words[ at ].text );

   return 1 + ( at + 1 < count && isOf( &words[ at + 1 ], yearWords ) );
}

/* In "do 2000 złotych" there is no year. */
static xBool endsPhrase( const Word *words, int count, int at )
{
   return at >= count || words[ at ].quoted || isCapital( words[ at ].text ) || isOf( &words[ at ], closedWords ) ||
          isOf( &words[ at ], verbWords ) || familyOf( words[ at ].text ) >= 0;
}

/* "15.01.2027", "15-01-2027", "15.01" and "15.01." The year is 0 when there is none. "3.5" is only a number. */
static xBool readFigures( const char *text, int *day, int *month, int *year )
{
   const size_t dot  = strcspn( text, "." );
   char         more = 0;

   if( sscanf( text, "%2d.%2d.%4d%c", day, month, year, &more ) == 3 ||
       sscanf( text, "%2d-%2d-%4d%c", day, month, year, &more ) == 3 )
      return *day > 0 && *month > 0 && *year > 999;
   *year = 0;

   return dot < 3 && sscanf( text, "%2d.%2d%c", day, month, &more ) > 1 && isDigit( text[ dot + 1 ] ) &&
          isDigit( text[ dot + 2 ] ) && ( text[ dot + 3 ] == 0 || strcmp( text + dot + 3, "." ) == 0 ) &&
          *day > 0 && *month > 0;
}

/* "Jadę do Gdańska 15.01" and "co robię 15.01?" say when, and "mam Ubuntu 24.04", "chleb kosztuje 5.12" and "o 10.05"
 * do not.
 */
static xBool isDayThere( const Word *words, int count, int at )
{
   static const char *versions[] = { "wersja", "wersję", "wersji", "version", NULL };
   static const char *doing[]    = { "robię", "robi", "robimy", "robią", "robiłem", "robiłam", NULL };
   const Word        *last       = &words[ at - 1 ];

   if( at == 0 || rowOf( last, weekdays, 7 ) >= 0 )
      return T;
   if( last->quoted || !endsPhrase( words, count, at + 1 ) || isOf( last, closedWords ) || isOf( last, versions ) )
      return F;
   if( isOf( last, verbWords ) || familyOf( last->text ) >= 0 )
      return isOf( last, dayWords ) || isOf( last, beWords ) || isOf( last, doing );

   return !isCapital( last->text ) || ( at > 1 && isOf( last - 1, nounWords ) );
}

/* A time that begins at the given word: 2026-12-24, 14 maja, 14 maja 2027 roku, jutro. When it is named,
 * it stands after "w", "od" or "do", and then it can be also: piątek, piątek 8 stycznia, maju 2027, 2027
 * roku, zeszłym tygodniu, weekend. What comes back every week or every year is looked for after the day base,
 * or before it when side is less than 0. The number of its words is returned, or 0 when there is none.
 */
static int readNear( const Word *words, int count, int at, int64_t base, int side, xBool named, Span *span )
{
   const int64_t today  = todayOf();
   const int64_t monday = today - ( today + 3 ) % 7;
   const Word   *word   = &words[ at ];
   const Word   *next   = IIF( at + 1 < count, word + 1, NULL );
   char         *text   = span->from;
   int64_t       first  = 0;
   int64_t       last   = 0;
   int64_t       rest   = 0; /* the days added at the end */
   int           size   = 0;
   int           year   = 0;
   int           day    = 0;
   int           month  = 0;
   int           row;

   if( at >= count || word->quoted )
      return 0;

   if( strchr( word->text, '-' ) != NULL && adg_days( word->text, &first, &last ) )
   {
      strcpy( text, word->text );
      size = 1;
   }
   else if( readFigures( word->text, &day, &month, &year ) &&
            ( year > 0 || named || isDayThere( words, count, at ) ) )
      size = IIF( year > 0, writeDate( text, year, month, day ), writeNearest( text, base, month, day, side ) );
   else if( ( row = rowOf( word, nearDays, 5 ) ) >= 0 )
   {
      adg_day_text( today + row - 2, text );
      size = 1;
   }
   else if( isDigit( *word->text ) && numberOf( word ) > 0 && next != NULL && ( row = rowOf( next, months, 12 ) ) >= 0 )
   {
      size = readYear( words, count, at + 2, &year );
      if( !IIF( size > 0, writeDate( text, year, row + 1, numberOf( word ) ),
                writeNearest( text, base, row + 1, numberOf( word ), side ) ) )
         return 0;
      size += 2;
   }
   else if( next != NULL && ( isOf( word, lastWords ) || isOf( word, nextWords ) || isOf( word, thisWords ) ) &&
            ( named || endsWith( word->text, "ego" ) || endsWith( word->text, "ej" ) ||
              strchr( "lLnN", *word->text ) != NULL ) )
   {
      const int move = IIF( isOf( word, lastWords ), -1, IIF( isOf( word, nextWords ), 1, 0 ) );

      size = 2;
      if( ( row = rowOf( next, weekdays, 7 ) ) >= 0 )
      {
         first = monday + 7 * move + row;
         if( move == 0 && IIF( side < 0, first > today, first < today ) )
            first += IIF( side < 0, -7, 7 );
         adg_day_text( first, text );
      }
      else if( isOf( next, endWords ) )
      {
         adg_day_text( monday + 7 * move + 5, text );
         rest = 1;
      }
      else if( ( row = rowOf( next, units, UNITS ) ) <= UNIT_DAY || !writeUnit( text, row, move ) )
         return 0;
   }
   else if( !named )
      return 0;
   else if( ( row = rowOf( word, weekdays, 7 ) ) >= 0 )
   {
      /* In "w piątek 8 stycznia" the date says which Friday it is. */
      if( next != NULL && isDigit( *next->text ) &&
          ( size = readNear( words, count, at + 1, base, side, F, span ) ) > 0 )
         return size + 1;
      first = ( row - ( base + 3 ) % 7 + 7 ) % 7;
      if( side < 0 || first == 0 )
         first += IIF( side < 0, -7, 7 );
      adg_day_text( base + first, text );
      size = 1;
   }
   else if( ( row = rowOf( word, months, 12 ) ) >= 0 )
   {
      size = readYear( words, count, at + 1, &year );
      if( !IIF( size > 0, writeDate( text, year, row + 1, 0 ), writeNearest( text, base, row + 1, 0, side ) ) )
         return 0;
      ++size;
   }
   else if( isOf( word, endWords ) )
   {
      first = base - ( base + 3 ) % 7 + 5;
      if( IIF( side < 0, first >= base, first < base - 1 ) )
         first += IIF( side < 0, -7, 7 );
      adg_day_text( first, text );
      rest = 1;
      size = 1;
   }
   else if( ( size = readYear( words, count, at, &year ) ) > 1 ||
            ( size == 1 && endsPhrase( words, count, at + 1 ) ) )
      writeDate( text, year, 0, 0 );
   else if( size == 0 && isOf( word, yearWords ) && readYear( words, count, at + 1, &year ) == 1 )
   {
      writeDate( text, year, 0, 0 );
      size = 2;
   }
   else
      return 0;

   strcpy( span->until, span->from );
   if( rest > 0 && adg_days( span->from, &first, &last ) )
      adg_day_text( last + rest, span->until );

   return size;
}

static int readTime( const Word *words, int count, int at, int side, xBool named, Span *span )
{
   return readNear( words, count, at, todayOf(), side, named, span );
}

/* "Tydzień", "3 dni" and "dwa lata" are counted from today, "2020 roku" is a year and "godziny 10" is an hour. The
 * number of the words is returned, or 0.
 */
static int readCount( const Word *words, int count, int at, int *unit, int *number )
{
   const int some = IIF( at < count, IIF( isOf( &words[ at ], someWords ), 1, numberOf( &words[ at ] ) ), 0 );
   const int next = at + IIF( some > 0, 1, 0 );

   *number = IIF( some > 0, some, 1 );
   *unit   = IIF( next < count && some < 1000, rowOf( &words[ next ], units, UNITS ), -1 );
   if( *unit == UNIT_HOUR && next + 1 < count && isDigit( *words[ next + 1 ].text ) )
      *unit = -1;

   return IIF( *unit >= 0, next + 1 - at, 0 );
}

/* A week ago is the same day of the week, so it is counted in days. An hour ago it was still today. */
static xBool writeCount( Span *span, int unit, int number )
{
   static const int days[]  = { 0, 1, 7 };
   const xBool      written = IIF( unit <= UNIT_WEEK, writeUnit( span->from, UNIT_DAY, days[ unit ] * number ),
                                   writeUnit( span->from, unit, number ) );

   strcpy( span->until, span->from );

   return written;
}

static xBool isTimed( const Sentence *one )
{
   return *one->from != 0 || *one->until != 0;
}

/* T is returned for "jutro", "piątek", "14" and "maja". */
static xBool isTimeWord( const Word *word )
{
   int64_t first;
   int64_t last;

   return rowOf( word, nearDays, 5 ) >= 0 || rowOf( word, weekdays, 7 ) >= 0 || rowOf( word, months, 12 ) >= 0 ||
          isOf( word, yearWords ) || ( !word->quoted && adg_days( word->text, &first, &last ) );
}

/* The comma is cut off after a time: "w piątek, 8 stycznia 2027, idę do lekarza". */
static void cutCommas( Word *words, int count )
{
   int day, month, year;

   for( int i = 0; i < count; ++i )
   {
      const size_t length = strlen( words[ i ].text );

      if( words[ i ].quoted || length < 2 || words[ i ].text[ length - 1 ] != ',' )
         continue;
      words[ i ].text[ length - 1 ] = 0;
      if( !isTimeWord( &words[ i ] ) && !readFigures( words[ i ].text, &day, &month, &year ) )
         words[ i ].text[ length - 1 ] = ',';
   }
}

/* "Od 4 do 15 stycznia" has one month for both days, and "od 28 do 3 stycznia" begins in the month before. In "od
 * piątku do niedzieli" and "od maja do lipca" the first time is the last one before the other. The number of the
 * words is returned, or 0.
 */
static int readPeriod( const Word *words, int count, int at, int side, Span *span )
{
   Span    last = { "", "" };
   int64_t first;
   int64_t ignored;
   int     size;
   int     more;

   if( at + 3 >= count || !isOf( &words[ at ], sinceWords ) )
      return 0;
   if( isDigit( *words[ at + 1 ].text ) && isOf( &words[ at + 2 ], untilWords ) && isDigit( *words[ at + 3 ].text ) )
   {
      size = readTime( words, count, at + 3, side, F, &last );
      if( size > 1 )
      {
         const int day   = numberOf( &words[ at + 1 ] );
         const int month = atoi( last.from ) * 12 + atoi( last.from + 5 ) - 1 - ( day > atoi( last.from + 8 ) );

         strcpy( span->until, last.from );
         return IIF( writeDate( span->from, month / 12, month % 12 + 1, day ), size + 3, 0 );
      }
   }

   size = readTime( words, count, at + 1, side, T, span );
   if( size == 0 || at + size + 2 >= count || !isOf( &words[ at + size + 1 ], untilWords ) )
      return 0;
   more = readTime( words, count, at + size + 2, side, T, &last );
   if( more == 0 || !adg_days( last.from, &first, &ignored ) )
      return 0;
   readNear( words, count, at + 1, first, -1, T, span );
   strcpy( span->until, last.until );

   return size + more + 2;
}

/* "W latach 2015-2019" and "4-15 stycznia" */
static int readRange( const Word *words, int count, int at, int side, Span *span )
{
   static const char *manyWords[] = { "latach", "dniach", NULL };
   const int          start       = at + isOf( &words[ at ], onWords );
   const int          place       = start + ( start < count && isOf( &words[ start ], manyWords ) );
   int                first       = 0;
   int                last        = 0;
   int                year        = 0;
   int                size;
   int                row;
   char               more;

   if( place >= count || words[ place ].quoted ||
       ( sscanf( words[ place ].text, "%4d-%4d%c", &first, &last, &more ) != 2 &&
         sscanf( words[ place ].text, "%4d–%4d%c", &first, &last, &more ) != 2 ) || first < 1 || last < 1 )
      return 0;
   if( place + 1 < count && ( row = rowOf( &words[ place + 1 ], months, 12 ) ) >= 0 )
   {
      size = readYear( words, count, place + 2, &year );
      if( !IIF( size > 0, writeDate( span->until, year, row + 1, last ),
                writeNearest( span->until, todayOf(), row + 1, last, side ) ) ||
          !writeDate( span->from, atoi( span->until ), row + 1, first ) )
         return 0;
      return place + 2 + size - at;
   }

   return IIF( first > 999 && last > 999 && writeDate( span->from, first, 0, 0 ) &&
                  writeDate( span->until, last, 0, 0 ),
               place + 1 - at, 0 );
}

/* "31 lutego" and "2027-02-30" look like a day, and there is no such day. */
static xBool isNoDay( const Word *words, int count, int at )
{
   int  day, month, year;
   char more;

   if( at >= count || words[ at ].quoted || !isDigit( *words[ at ].text ) )
      return F;

   return ( at + 1 < count && numberOf( &words[ at ] ) > 0 && rowOf( &words[ at + 1 ], months, 12 ) >= 0 ) ||
          ( readFigures( words[ at ].text, &day, &month, &year ) && year > 0 ) ||
          sscanf( words[ at ].text, "%4d-%2d-%2d%c", &year, &month, &day, &more ) == 3;
}

/* "Od 15 stycznia pracuję w banku" said a few days before is about the next January, and not about the last one. T is
 * returned when the next time is so near.
 */
static xBool isSoon( const Span *last, const Span *next )
{
   int64_t first = 0;
   int64_t other = 0;
   int64_t ignored;

   return adg_days( last->from, &first, &ignored ) && adg_days( next->from, &other, &ignored ) &&
          other - first > 300 && other > todayOf() && other - todayOf() <= 31;
}

/* The place of the time itself is returned, behind "od", "do", "w" or "za" and behind "dnia" and "w dniu". */
static int placeOfTime( const Word *words, int count, int at )
{
   static const char *dateWords[] = { "dnia", "dniu", NULL };

   at += isOf( &words[ at ], sinceWords ) || isOf( &words[ at ], untilWords ) || isOf( &words[ at ], onWords ) ||
         isOf( &words[ at ], afterWords );

   return at + ( at + 1 < count && isOf( &words[ at ], dateWords ) && isDigit( *words[ at + 1 ].text ) );
}

/* The times are taken out of the words and put in the sentence. A past verb, with side less than 0, is
 * about the last Friday, and any other one about the next. What is so "od piątku" began on the last one,
 * unless it is only going to be.
 */
static Saying takeTimes( Word *words, int *count, int side, Sentence *to )
{
   int64_t first  = INT64_MIN;
   int64_t last   = INT64_MAX;
   int64_t ignored;
   xBool   yearly = F;
   xBool   being  = F;

   for( int i = 0; i < *count; ++i )
   {
      yearly = yearly || isOf( &words[ i ], yearlyWords );
      being  = being || isOf( &words[ i ], beWords ) || isOf( &words[ i ], haveWords );
   }
   yearly = yearly && being;
   for( int i = 0; i < *count; ++i )
      yearly = yearly || isOf( &words[ i ], bornWords );

   for( int i = 0; i < *count; )
   {
      const Word *word  = &words[ i ];
      const int   left  = *count - i;
      const xBool since = isOf( word, sinceWords );
      const xBool till  = isOf( word, untilWords );
      const int   at    = placeOfTime( words, *count, i );
      const int   way   = IIF( since, IIF( side > 0, 1, -1 ), IIF( side < 0, -1, 1 ) );
      const xBool edge  = ( since || till ) && left > 2 && isOf( &words[ at ], edgeWords );
      Span        span  = { "", "" };
      Span        next  = { "", "" };
      int         size  = 0;
      int         unit  = -1;
      int         number;

      /* "Po 14 maja" is not that day, and "od poniedziałku do piątku pracuję" is every week. */
      if( left > 1 && isOf( word, nearWords ) )
      {
         i += 2;
         continue;
      }
      if( since && side == 0 && left > 3 && rowOf( word + 1, weekdays, 7 ) == 0 && isOf( word + 2, untilWords ) &&
          rowOf( word + 3, weekdays, 7 ) > 3 && ( left == 4 || !isDigit( *word[ 4 ].text ) ) )
      {
         i += 4;
         continue;
      }
      if( at + 1 < *count && isOf( &words[ at ], someWords ) && rowOf( &words[ at + 1 ], units, UNITS ) > UNIT_HOUR &&
          ( since || isOf( word, afterWords ) || ( at + 2 < *count && isOf( &words[ at + 2 ], agoWords ) ) ) )
         return SAY_NO_TIME;

      if( isOf( word, afterWords ) )
         size = IIF( ( size = readCount( words, *count, at, &unit, &number ) ) > 0 && writeCount( &span, unit, number ),
                     size, 0 );
      else if( ( size = readPeriod( words, *count, i, side, &span ) ) > 0 ||
               ( size = readRange( words, *count, i, side, &span ) ) > 0 )
      {
         if( isTimed( to ) )
            return SAY_COMPLEX;
         strcpy( to->from, span.from );
         strcpy( to->until, span.until );
         removeWords( words, count, i, size );
         continue;
      }
      else if( edge && ( unit = rowOf( &words[ at + 1 ], units, UNITS ) ) > UNIT_DAY &&
               writeUnit( span.from, unit, 0 ) )
      {
         strcpy( span.until, span.from );
         size = 2;
      }
      else if( edge && ( size = readTime( words, *count, at + 1, way, T, &span ) ) > 0 )
         ++size;
      else if( ( size = readCount( words, *count, at, &unit, &number ) ) > 0 &&
               ( ( since && unit >= 0 ) ||
                 ( at == i && at + size < *count && isOf( &words[ at + size ], agoWords ) ) ) &&
               writeCount( &span, unit, -number ) )
         size += IIF( since, 0, 1 );
      else
         size = readTime( words, *count, at, way, at > i, &span );
      if( size == 0 && isNoDay( words, *count, at ) )
         return SAY_NO_TIME;
      if( since && side == 0 && size > 0 && readTime( words, *count, at, 1, T, &next ) == size &&
          isSoon( &span, &next ) )
         span = next;

      /* A birthday without a year stays a part of the sentence: urodziny Oli są 14 maja. */
      if( size == 2 && yearly && isDigit( *words[ at ].text ) && rowOf( &words[ at + 1 ], months, 12 ) >= 0 )
      {
         i = at + size;
         continue;
      }
      if( size == 0 )
      {
         ++i;
         continue;
      }
      if( IIF( since, *to->from != 0, IIF( till, *to->until != 0, isTimed( to ) ) ) )
         return SAY_COMPLEX;
      if( !till )
         strcpy( to->from, span.from );
      if( !since )
         strcpy( to->until, span.until );
      removeWords( words, count, i, at - i + size );
   }

   if( *to->from != 0 )
      adg_days( to->from, &first, &ignored );
   if( *to->until != 0 )
      adg_days( to->until, &ignored, &last );

   return IIF( first <= last, SAYINGS, SAY_NO_TIME );
}

/* ---------------------------------------------------------------------------------------------
   Times that come back every week
   --------------------------------------------------------------------------------------------- */

/* The days of the week are kept in one number, with one bit for each. Monday is the first. */
#define WORKDAYS     0x1F
#define WEEKENDS     0x60
#define EVERY_DAY    0x7F

/* The longest text of such a time: w poniedziałki, wtorki, środy, czwartki, piątki i niedziele. */
#define REPEAT_BYTES 96

static const char *everyDays[ 7 ][ FORMS ] = { { "poniedziałki", "mondays", NULL }, { "wtorki", "tuesdays", NULL },
                                               { "środy", "wednesdays", NULL },     { "czwartki", "thursdays", NULL },
                                               { "piątki", "fridays", NULL },       { "soboty", "saturdays", NULL },
                                               { "niedziele", "sundays", NULL } };
static const char *dayParts[ 3 ][ FORMS ]  = { { "rano", "ranka", "morning", NULL },
                                               { "wieczór", "wieczoru", "evening", NULL },
                                               { "noc", "nocy", "night", NULL } };
static const char *inWords[]    = { "w", "we", "on", "at", NULL };
static const char *eachWords[]  = { "co", NULL };
static const char *everyWords[] = { "każdego", "każdej", "every", "each", NULL };
static const char *anyWords[]   = { "każdy", "każdą", "każde", NULL }; /* only behind "w" */
static const char *dailyWords[] = { "codziennie", "daily", NULL };
static const char *freeWords[]  = { "weekendy", "weekends", NULL };
static const char *workWords[]  = { "robocze", "powszednie", "roboczy", "powszedni", NULL };
static const char *turnWords[]  = { "drugi", "drugą", "drugie", "trzeci", "trzecią", "trzecie", "czwarty", "czwartą",
                                    "second", "other", "third", NULL };

/* These words say that it is so as a rule. */
static const char *usualWords[] = { "zwykle", "zazwyczaj", "przeważnie", "najczęściej", "zawsze", "usually", "always",
                                    NULL };

/* Monday is 0. */
static int weekdayOf( int64_t day )
{
   return ( int )( ( ( day + 3 ) % 7 + 7 ) % 7 );
}

/* The word without the comma or the colon at its end. */
static Word bareOf( const Word *word, char bare[ 64 ] )
{
   cutText( bare, 64, word->text, strcspn( word->text, ",:" ) );

   return ( Word ){ bare, word->quoted };
}

/* The days are written always in the same way: w poniedziałki, środy i piątki; w weekendy; codziennie. */
static void writeDays( int days, xBool english, char text[ REPEAT_BYTES ] )
{
   static const char *names[ 7 ][ 2 ] = { { "poniedziałki", "Mondays" },  { "wtorki", "Tuesdays" },
                                          { "środy", "Wednesdays" },      { "czwartki", "Thursdays" },
                                          { "piątki", "Fridays" },        { "soboty", "Saturdays" },
                                          { "niedziele", "Sundays" } };
   static const int   sets[]          = { EVERY_DAY, WORKDAYS, WEEKENDS };
   static const char *known[][ 2 ]    = { { "codziennie", "every day" }, { "w dni robocze", "on weekdays" },
                                          { "w weekendy", "on weekends" } };
   int                left            = 0;
   int                size;

   for( int i = 0; i < 3; ++i )
      if( days == sets[ i ] )
      {
         strcpy( text, known[ i ][ english ] );
         return;
      }
   for( int i = 0; i < 7; ++i )
      left += days >> i & 1;
   size = snprintf( text, REPEAT_BYTES, "%s ", IIF( english, "on", IIF( ( days & 3 ) == 2, "we", "w" ) ) );
   for( int i = 0; i < 7; ++i )
      if( days >> i & 1 )
      {
         --left;
         size += snprintf( text + size, ( size_t )( REPEAT_BYTES - size ), "%s%s", names[ i ][ english ],
                           IIF( left > 1, ", ", IIF( left == 0, "", IIF( english, " and ", " i " ) ) ) );
      }
}

/* A time that comes back is read at the given word: w piątki, w poniedziałki, środy i piątki, co środę, w każdą
 * sobotę, codziennie, co rano, w weekendy. Its days of the week are put in days, and its usual form in text. The days
 * are 0 when they are not known, as in "co tydzień". The number of the words is returned, or 0.
 */
static int readRepeat( const Word *words, int count, int at, int *days, char text[ REPEAT_BYTES ] )
{
   static const char *englishWords[]  = { "on", "at", "every", "each", "daily", NULL };
   static const char *weekWords[]     = { "weekdays", NULL };
   static const char *daysWords[]     = { "dni", NULL };
   static const char *names[ 3 ][ 2 ] = { { "codziennie rano", "every morning" },
                                          { "codziennie wieczorem", "every evening" },
                                          { "codziennie w nocy", "every night" } };
   const xBool english = isOf( &words[ at ], englishWords );
   const int   within  = isOf( &words[ at ], inWords );
   const int   first   = at + within;
   const int   each    = first < count && ( isOf( &words[ first ], everyWords ) ||
                                            isOf( &words[ first ], IIF( within, anyWords, eachWords ) ) );
   char        bare[ 64 ];
   char        other[ 64 ];
   Word        word    = bareOf( &words[ at ], bare );
   Word        behind  = { other, T };
   int         next    = first + each;
   int         more;
   int         row;
   char       *room    = text;

   *days = IIF( isOf( &word, dailyWords ), EVERY_DAY, 0 );
   if( *days != 0 )
      writeDays( *days, english, text );
   if( *days != 0 || next == at || next >= count )
      return *days != 0;

   /* W poniedziałki, środy i piątki; co poniedziałek i czwartek */
   more = next;
   do
   {
      word = bareOf( &words[ more ], bare );
      row  = rowOf( &word, IIF( each, weekdays, everyDays ), 7 );
      if( row < 0 )
         break;
      *days |= 1 << row;
      next   = more + 1;
      more   = next + ( next < count && isOf( &words[ next ], andWords ) );
      more  += within && more < count && isOf( &words[ more ], inWords );
   } while( more < count );
   if( *days != 0 )
   {
      writeDays( *days, english, text );
      return next - at;
   }

   word = bareOf( &words[ next ], bare );
   if( next + 1 < count )
      behind = bareOf( &words[ next + 1 ], other );
   if( isOf( &word, IIF( each, endWords, freeWords ) ) )
      *days = WEEKENDS;
   else if( isOf( &behind, workWords ) &&
            IIF( each, rowOf( &word, units, UNITS ) == UNIT_DAY, isOf( &word, daysWords ) ) )
   {
      *days = WORKDAYS;
      ++next;
   }
   else if( !each && isOf( &word, weekWords ) )
      *days = WORKDAYS;
   else if( each && rowOf( &word, units, UNITS ) == UNIT_DAY )
      *days = EVERY_DAY;
   if( *days != 0 )
   {
      writeDays( *days, english, text );
      return next + 1 - at;
   }
   if( !each )
      return 0;
   row = rowOf( &word, dayParts, 3 );
   if( row >= 0 )
   {
      *days = EVERY_DAY;
      strcpy( text, names[ row ][ english ] );
      return next + 1 - at;
   }

   /* Co tydzień, co dwa miesiące, co drugi piątek */
   more = isOf( &word, turnWords ) || isOf( &word, someWords ) || numberOf( &word ) > 0;
   word = IIF( more, behind, word );
   row  = IIF( more, rowOf( &word, weekdays, 7 ), -1 );
   if( rowOf( &word, units, UNITS ) < 0 && row < 0 )
      return 0;
   *days = IIF( row < 0, 0, 1 << row );
   next += more + 1;
   for( int i = at, size = 0; i < next; ++i )
   {
      size += ( int )strlen( words[ i ].text ) + 1;
      if( size > REPEAT_BYTES )
         return 0;
   }
   joinWords( &room, words, at, next );
   if( endsWith( text, "," ) )
      text[ strlen( text ) - 1 ] = 0;
   makeSmall( text );

   return next - at;
}

/* The days of the week that are named in the text of an object, or 0: na basen w piątki o 18. It is noted in repeated
 * that it comes back, also when the days are not known. "Od poniedziałku do piątku" stands for all the days between.
 */
static int daysOf( const char *object, xBool *repeated )
{
   char text[ 256 ];
   char ignored[ REPEAT_BYTES ];
   Word words[ WORDS ];
   int  days  = 0;
   int  count = 0;

   *repeated = F;
   if( strlen( object ) < sizeof( text ) )
      count = cutWords( strcpy( text, object ), words );
   for( int i = 0; i < count && days == 0; ++i )
   {
      const int first = IIF( i + 3 < count && isOf( &words[ i ], sinceWords ) && isOf( &words[ i + 2 ], untilWords ),
                             rowOf( &words[ i + 1 ], weekdays, 7 ), -1 );
      const int last  = IIF( first >= 0, rowOf( &words[ i + 3 ], weekdays, 7 ), -1 );

      *repeated = readRepeat( words, count, i, &days, ignored ) > 0 || *repeated;
      for( int day = first; last >= 0; day = ( day + 1 ) % 7 )
      {
         days |= 1 << day;
         if( day == last )
            break;
      }
   }
   *repeated = *repeated || days != 0;

   return days;
}

/* T is returned when it is so again and again: na basen w piątki, mieszkanie co tydzień. */
static xBool comesBack( const char *object )
{
   xBool repeated;

   daysOf( object, &repeated );

   return repeated;
}

/* ---------------------------------------------------------------------------------------------
   One matter told in other words
   --------------------------------------------------------------------------------------------- */

#define STEM_BYTES   32
#define MATTER_WORDS 4

/* "Byłam na basenie", "idę na basen" and "chodzę na basen" are about one matter. It is kept as what stays of the
 * verb and of the words that matter in all their forms. So many bytes of the object come until the end of its first
 * such word, and until the end of the last one.
 */
typedef struct
{
   char   verb[ 80 ];
   char   words[ MATTER_WORDS ][ STEM_BYTES ];
   int    count;
   size_t first;
   size_t end;
} Matter;

/* To be somewhere and to go there are one matter. */
static const char *goWords[] = { "jest", "bywa", "idzie", "jedzie", "chodzi", "jeździ", "go", NULL };
#define GOING "@"


/* What stays of a name in all its forms is put in stem: basen and basenie; szkoła and szkole; joga and jodze; obiad and
 * obiedzie; kościół and kościele. The result does not have to be a word. Only sentences with the same verb are
 * compared in this way, so it does little harm when two other names are turned into the same text.
 */
static void stemOf( const char *word, char stem[ STEM_BYTES ] )
{
   static const char *sounds[][ 2 ] = { { "ść", "st" }, { "ści", "st" }, { "ździ", "zd" }, { "dzi", "d" },
                                        { "dź", "d" },  { "ci", "t" },   { "ć", "t" },     { "ń", "n" },
                                        { "ś", "s" },   { "ź", "z" },    { "rz", "r" },    { "dz", "g" },
                                        { "ek", "k" },  { "ł", "l" },    { "c", "k" } };
   static const char *ends[]        = { "iego", "iemu", "owi", "ów", "ow", "ami", "ach", "ego", "emu", "iem", "ych",
                                        "ich", "om", "em", "ej", "ym", "im", "a", "ą", "e", "ę", "i", "o", "u", "y" };
   xBool              again         = T;
   size_t             length;

   cutText( stem, STEM_BYTES, word, strlen( word ) );
   makeLower( stem );
   while( again )
   {
      again  = F;
      length = strlen( stem );
      for( size_t i = 0; i < sizeof( sounds ) / sizeof( *sounds ) && !again; ++i )
      {
         const size_t size = strlen( sounds[ i ][ 0 ] );

         again = length > size && endsWith( stem, sounds[ i ][ 0 ] );
         if( again )
            strcpy( stem + length - size, sounds[ i ][ 1 ] );
      }
      for( size_t i = 0; i < sizeof( ends ) / sizeof( *ends ) && !again; ++i )
      {
         const size_t size    = strlen( ends[ i ] );
         size_t       letters = 0;

         if( length <= size || !endsWith( stem, ends[ i ] ) )
            continue;
         for( size_t j = 0; j < length - size; ++j )
            letters += ( stem[ j ] & 0xC0 ) != 0x80;
         again = letters > IIF( i > 1 && i < 5, 2u, 1u ); /* more has to stay of "głowy" and "krowy" */
         if( again )
            stem[ length - size ] = 0;
      }
   }

   /* Las and lesie, kościół and kościele, mąż and męża differ also in a vowel. */
   for( char *c = strstr( stem, "ę" ); c != NULL; c = strstr( c, "ę" ) )
      memcpy( c, "ą", strlen( "ą" ) );
   for( size_t i = strlen( stem ); i-- > 0; )
   {
      if( strchr( "iuy", stem[ i ] ) != NULL || strncmp( stem + i, "ą", strlen( "ą" ) ) == 0 )
         break;
      if( strncmp( stem + i, "ó", strlen( "ó" ) ) == 0 )
         memmove( stem + i + 1, stem + i + 2, strlen( stem + i + 2 ) + 1 );
      else if( strchr( "aeo", stem[ i ] ) == NULL )
         continue;
      stem[ i ] = 'o';
      break;
   }
}

/* T is returned for the verbs of goWords in all their forms. */
static xBool isGoing( const char *verb )
{
   static int rows[ sizeof( goWords ) / sizeof( *goWords ) ] = { -2 };
   const int  row       = familyOf( verb );

   for( int i = 0; rows[ 0 ] == -2 && goWords[ i ] != NULL; ++i )
      rows[ i + 1 ] = familyOf( goWords[ i ] );
   rows[ 0 ] = -1;
   for( int i = 0; row >= 0 && goWords[ i ] != NULL; ++i )
      if( rows[ i + 1 ] == row )
         return T;

   return F;
}

/* "Rano", "o 18" and "o dziesiątej" say at what hour. The number of the words is returned, or 0. */
static int countHour( const Word *words, int count, int at )
{
   const int size = startsWith( words + at, count - at, hourPhrases );

   if( size == 0 && at + 1 < count && isOf( &words[ at ], atWords ) && !words[ at + 1 ].quoted &&
       ( isOf( &words[ at + 1 ], hourWords ) || isDigit( *words[ at + 1 ].text ) ) )
      return 2;

   return size;
}

static Matter matterOf( const char *relation, const char *object )
{
   Matter      matter = { .count = 0 };
   char        verb[ 64 ];
   char        text[ 256 ];
   char        ignored[ REPEAT_BYTES ];
   const char *rest   = verbOf( relation, verb, sizeof( verb ) );
   Word        words[ WORDS ];
   int         count;
   int         days;
   size_t      length;

   if( isGoing( verb ) )
      strcpy( matter.verb, GOING );
   else if( !rootOf( verb, matter.verb, sizeof( matter.verb ) ) )
      strcpy( matter.verb, verb );
   makeLower( matter.verb );
   length = strlen( matter.verb );
   cutText( matter.verb + length, sizeof( matter.verb ) - length, rest, strlen( rest ) );

   cutText( text, sizeof( text ), object, strlen( object ) );
   count = cutWords( text, words );
   for( int i = 0; i < count && matter.count < MATTER_WORDS; )
   {
      int size = countHour( words, count, i );

      if( size == 0 )
         size = readRepeat( words, count, i, &days, ignored );
      if( size > 0 )
      {
         i += size;
         continue;
      }
      words[ i ].text[ strcspn( words[ i ].text, ",;" ) ] = 0;
      if( *words[ i ].text != 0 && !isOf( &words[ i ], closedWords ) && !isOf( &words[ i ], placeWords ) &&
          !isOf( &words[ i ], ownWords ) && !isDigit( *words[ i ].text ) )
      {
         stemOf( words[ i ].text, matter.words[ matter.count ] );
         matter.end = ( size_t )( words[ i ].text - text ) + strlen( words[ i ].text );
         if( matter.count++ == 0 )
            matter.first = matter.end;
      }
      ++i;
   }

   return matter;
}

/* T is returned when each word of the one is also in the other. */
static xBool holds( const Matter *other, const Matter *one )
{
   for( int i = 0; i < one->count; ++i )
   {
      xBool found = F;

      for( int j = 0; j < other->count && !found; ++j )
         found = strcmp( one->words[ i ], other->words[ j ] ) == 0;
      if( !found )
         return F;
   }

   return T;
}

/* "Jadłam zupę pomidorową" and "jadłam zupę", and also "byłam na basenie" and "byłam na dużym basenie" are about one
 * matter. "Byłam" alone is about nothing, and "biegałam" is about the same as "biegałam po parku".
 */
static xBool isSameMatter( const Matter *one, const Matter *other )
{
   if( strcmp( one->verb, other->verb ) != 0 )
      return F;
   if( one->count == 0 || other->count == 0 )
      return one->count == other->count || strncmp( one->verb, GOING, strlen( GOING ) ) != 0;

   return strcmp( one->words[ 0 ], other->words[ 0 ] ) == 0 || holds( one, other ) || holds( other, one );
}

/* T is returned when it is asked about what was told: "jem zupę" is also about "jadłam zupę pomidorową", and "jem zupę
 * pomidorową" is not about "jadłam zupę".
 */
static xBool isAbout( const Matter *asked, const Matter *told )
{
   return isSameMatter( asked, told ) && holds( told, asked );
}

/* The same for a whole statement. What is said about someone or something else is another matter. */
static Matter matterAbout( const char *subject, const char *relation, const char *object )
{
   Matter       matter = matterOf( relation, object );
   const size_t length = strlen( matter.verb );
   char         stem[ STEM_BYTES ];

   if( !among( subject, ownNames ) )
   {
      stemOf( subject, stem );
      snprintf( matter.verb + length, sizeof( matter.verb ) - length, "|%s", stem );
   }

   return matter;
}

/* ---------------------------------------------------------------------------------------------
   How the user wants the program to behave
   --------------------------------------------------------------------------------------------- */

/* It is kept in the memory like everything else, so it is seen in the profile and is undone when it is deleted there:
 * chcę krótkich odpowiedzi rano, nie chcę pytań, chcę ciszy przed 10.
 */
typedef enum
{
   MANNER_SHORT,     /* only the answer itself is given */
   MANNER_QUESTIONS, /* the program asks by itself */
   MANNER_REMINDERS, /* the program reminds by itself */
   MANNER_SILENCE,   /* the program says nothing by itself at the given time */
   MANNER_KINDS
} MannerKind;

#define MANNERS  32
#define FULL_DAY ( 24 * 60 )

typedef struct
{
   MannerKind kind;
   xBool      wanted;
   int        days;                /* the days of the week, or 0 when they were not given */
   int        begins;              /* minutes of the day, and over midnight when begins is greater than ends */
   int        ends;
   xBool      exact;               /* they were given by the clock, and not as "rano" */
   int64_t    first;               /* the days on which it is so */
   int64_t    last;
   char       topic[ STEM_BYTES ]; /* only the questions or the reminders about it are not wanted */
   uint64_t   id;                  /* the first experience of the statement */
   xBool      replaced;            /* something else was said later about all its time */
} Manner;

static Manner manners[ MANNERS ];
static int    mannerCount = 0;

/* "10", "10:30" and "dziesiątą" are turned into minutes. F is returned for any other word. */
static xBool readClock( const Word *word, int *minutes )
{
   int  hour   = 0;
   int  minute = 0;
   char more   = 0;

   for( int i = 0; hourWords[ i ] != NULL && !word->quoted; ++i )
   {
      const size_t size = strlen( hourWords[ i ] ) - strlen( "ej" );

      if( strncmp( word->text, hourWords[ i ], size ) == 0 &&
          ( strcmp( word->text + size, "ej" ) == 0 || strcmp( word->text + size, "ą" ) == 0 ) )
      {
         *minutes = 60 * ( i + 1 );
         return T;
      }
   }
   if( word->quoted || !isDigit( *word->text ) ||
       ( sscanf( word->text, "%2d%c", &hour, &more ) != 1 &&
         sscanf( word->text, "%2d:%2d%c", &hour, &minute, &more ) != 2 &&
         sscanf( word->text, "%2d.%2d%c", &hour, &minute, &more ) != 2 ) ||
       hour > 24 || minute > 59 )
      return F;
   *minutes = IIF( hour == 24, FULL_DAY, 60 * hour + minute );

   return T;
}

/* At what time it is so: w weekendy, rano, przed 10, po 18, od 12 do 14. "Przed 9 i po 20" goes over midnight. F is
 * returned when anything else is left in the words.
 */
static xBool readScope( const Word *words, int count, int at, Manner *to )
{
   static const struct
   {
      const char *name[ 2 ];
      int         begins;
      int         ends;
   } parts[]                         = { { { "rano", NULL }, 5, 11 },
                                         { { "przed południem", NULL }, 5, 12 },
                                         { { "w południe", NULL }, 12, 14 },
                                         { { "po południu", NULL }, 12, 18 },
                                         { { "popołudniu", NULL }, 12, 18 },
                                         { { "wieczorem", NULL }, 18, 24 },
                                         { { "w nocy", NULL }, 22, 5 },
                                         { { "in the morning", NULL }, 5, 11 },
                                         { { "in the evening", NULL }, 18, 24 } };
   static const char *beforeWords[]  = { "przed", "before", NULL };
   static const char *behindWords[]  = { "po", "after", NULL };
   static const char *betweenWords[] = { "między", "between", NULL };
   static const char *withinWords[]  = { "a", "and", "do", "until", "to", NULL };
   int                from           = -1;
   int                until          = -1;

   while( at < count )
   {
      char      ignored[ REPEAT_BYTES ];
      int       days = 0;
      int       size = readRepeat( words, count, at, &days, ignored );
      const int left = count - at;

      if( size > 0 && days == 0 )
         return F;
      to->days |= days;
      for( size_t i = 0; i < sizeof( parts ) / sizeof( *parts ) && size == 0; ++i )
      {
         size = startsWith( words + at, left, ( const char ** )parts[ i ].name );
         if( size > 0 && ( from >= 0 || until >= 0 ) )
            return F;
         from  = IIF( size > 0, 60 * parts[ i ].begins, from );
         until = IIF( size > 0, 60 * parts[ i ].ends, until );
      }
      if( size == 0 && at > 1 && left > 1 && isOf( &words[ at ], andWords ) )
         size = 1;
      if( size == 0 )
      {
         if( left > 1 && until < 0 && isOf( &words[ at ], beforeWords ) && readClock( &words[ at + 1 ], &until ) )
            size = 2;
         else if( left > 1 && from < 0 && isOf( &words[ at ], behindWords ) && readClock( &words[ at + 1 ], &from ) )
            size = 2;
         else if( left > 3 && from < 0 && until < 0 &&
                  ( isOf( &words[ at ], sinceWords ) || isOf( &words[ at ], betweenWords ) ) &&
                  isOf( &words[ at + 2 ], withinWords ) && readClock( &words[ at + 1 ], &from ) &&
                  readClock( &words[ at + 3 ], &until ) )
            size = 4;
         else
            return F;
         to->exact = T;
      }
      at += size;
   }
   to->begins = IIF( from < 0, 0, from );
   to->ends   = IIF( until < 0, FULL_DAY, until );

   return T;
}

/* A statement is read as a wish about the program: wolę krótkie odpowiedzi, nie chcę pytań o pracę, chcę ciszy w
 * weekendy. What is wanted is told by a confirmed statement. F is returned for any other one, such as "lubię ciszę".
 */
static xBool readManner( const char *relation, const char *object, Manner *to )
{
   static const char *wantWords[]                   = { "chcę", "potrzebuję", "want", "need", NULL };
   static const char *likeWords[]                   = { "wolę", "lubię", "prefer", "like", NULL };
   static const char *shortWords[]                  = { "krótkie", "krótkich", "krótsze", "krótszych", "zwięzłe",
                                                        "zwięzłych", "short", "shorter", "brief", NULL };
   static const char *fullWords[]                   = { "długie", "długich", "dłuższe", "dłuższych", "pełne", "pełnych",
                                                        "dokładne", "dokładnych", "szczegółowe", "szczegółowych",
                                                        "long", "longer", "full", "detailed", NULL };
   static const char *aboutWords[]                  = { "o", "about", NULL };
   static const char *names[ MANNER_KINDS ][ FORMS ] = { { "odpowiedzi", "answers", NULL },
                                                         { "pytań", "pytania", "questions", NULL },
                                                         { "przypomnień", "przypomnienia", "reminders", NULL },
                                                         { "ciszy", "silence", NULL } };
   const xBool        wants                          = among( relation, wantWords );
   char               text[ 256 ];
   Word               words[ WORDS ];
   int                count;
   xBool              full;
   xBool              sized;

   if( ( !wants && !among( relation, likeWords ) ) || strlen( object ) >= sizeof( text ) )
      return F;
   count = cutWords( strcpy( text, object ), words );
   if( count < 1 )
      return F;
   full  = isOf( &words[ 0 ], fullWords );
   sized = full || isOf( &words[ 0 ], shortWords );
   if( sized && ( count < 2 || rowOf( &words[ 1 ], names, MANNER_KINDS ) != MANNER_SHORT ) )
      return F;
   if( !sized && ( !wants || rowOf( &words[ 0 ], names, MANNER_KINDS ) <= MANNER_SHORT ) )
      return F;

   *to = ( Manner ){ .kind   = IIF( sized, MANNER_SHORT, ( MannerKind )rowOf( &words[ 0 ], names, MANNER_KINDS ) ),
                     .wanted = !full,
                     .ends   = FULL_DAY,
                     .first  = INT64_MIN,
                     .last   = INT64_MAX };
   if( ( to->kind != MANNER_QUESTIONS && to->kind != MANNER_REMINDERS ) || count < 3 ||
       !isOf( &words[ 1 ], aboutWords ) )
      return readScope( words, count, 1 + sized, to );
   for( int i = 2; i < count && *to->topic == 0; ++i )
      if( !isOf( &words[ i ], ownWords ) && !isOf( &words[ i ], closedWords ) )
         stemOf( words[ i ].text, to->topic );

   return *to->topic != 0;
}

/* "Przed 10", "po 18" and "przed 9 i po 20" for all the days are put instead of the first and the last hour of the
 * program.
 */
static xBool isLimit( const Manner *one )
{
   return one->kind == MANNER_SILENCE && one->wanted && one->exact && one->days == 0 && one->first == INT64_MIN &&
          one->last == INT64_MAX &&
          ( one->begins > one->ends || ( one->begins == 0 ) != ( one->ends == FULL_DAY ) );
}

/* T is returned when the wish is about all the time. */
static xBool isAlways( const Manner *one )
{
   return one->days == 0 && one->begins == 0 && one->ends == FULL_DAY && one->first == INT64_MIN &&
          one->last == INT64_MAX;
}

/* T is returned when the later wish is about the same and about all the time of the earlier one, so nothing stays of
 * the earlier one.
 */
static xBool covers( const Manner *later, const Manner *earlier )
{
   if( later->kind != earlier->kind || strcmp( later->topic, earlier->topic ) != 0 )
      return F;
   if( isAlways( later ) )
      return T;

   /* "Przed 10" is said instead of "przed 9", and the evening stays as it was. At any other hour the program can talk,
    * also when it had to be silent before.
    */
   if( isLimit( later ) && isLimit( earlier ) )
      return ( earlier->ends == FULL_DAY || later->ends != FULL_DAY ) &&
             ( earlier->begins == 0 || later->begins != 0 );
   if( isLimit( later ) )
      return isAlways( earlier );

   return ( later->days == 0 || ( earlier->days != 0 && ( earlier->days & ~later->days ) == 0 ) ) &&
          later->first <= earlier->first && later->last >= earlier->last &&
          ( ( later->begins == 0 && later->ends == FULL_DAY ) ||
            ( later->begins == earlier->begins && later->ends == earlier->ends ) ||
            ( earlier->begins < earlier->ends && later->begins < later->ends && later->begins <= earlier->begins &&
              later->ends >= earlier->ends ) );
}

/* All the wishes that are in force are read from the memory. The last one is at the end, because it decides. */
static void loadManners( const AdgMemory *memory )
{
   const AdgExperience *firsts[ MANNERS ];
   const AdgExperience *item = NULL;

   mannerCount = 0;
   while( ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
   {
      Manner       one;
      AdgStatement all;
      int          at = 0;

      if( !isMyself( item->subject ) || !readManner( item->relation, item->object, &one ) )
         continue;
      while( at < mannerCount && !adg_belongs( memory, item, firsts[ at ] ) )
         ++at;

      /* When there is no more room, one that is not in force any more is left out, or the oldest one. */
      if( at == MANNERS )
         for( at = MANNERS - 1; at > 0 && !manners[ at ].replaced; --at )
            ;
      if( at < mannerCount )
      {
         --mannerCount;
         memmove( manners + at, manners + at + 1, ( size_t )( mannerCount - at ) * sizeof( *manners ) );
         memmove( firsts + at, firsts + at + 1, ( size_t )( mannerCount - at ) * sizeof( *firsts ) );
      }
      all = adg_statement( memory, INT64_MAX, item );
      if( ( all.fact.answer != ADG_YES && all.fact.answer != ADG_NO ) || all.fact.assumed || all.fact.reported ||
          all.fact.ended )
         continue;
      one.wanted = one.wanted == ( all.fact.answer == ADG_YES );
      one.id     = all.first->id;
      if( *item->from != 0 || *item->until != 0 )
      {
         one.first = item->begins;
         one.last  = item->ends;
      }
      for( int i = 0; i < mannerCount; ++i )
         manners[ i ].replaced = manners[ i ].replaced || covers( &one, &manners[ i ] );
      firsts[ mannerCount ]    = all.first;
      manners[ mannerCount++ ] = one;
   }
}

/* T is returned for the statement of a wish that is not in force any more, because something else was said later. */
static xBool isReplaced( uint64_t id )
{
   for( int i = 0; i < mannerCount; ++i )
      if( manners[ i ].id == id )
         return manners[ i ].replaced;

   return F;
}

/* T is returned when the wish is about this time. */
static xBool isAt( const Manner *one, time_t when )
{
   const struct tm *local  = localtime( &when );
   const int        minute = 60 * local->tm_hour + local->tm_min;
   const int64_t    day    = adg_day_of( ( int64_t )when );

   return day >= one->first && day <= one->last &&
          ( one->days == 0 || ( one->days >> ( local->tm_wday + 6 ) % 7 & 1 ) ) &&
          IIF( one->begins < one->ends, minute >= one->begins && minute < one->ends,
               minute >= one->begins || minute < one->ends );
}

/* What was said last about this time decides. By itself the program answers in full, asks and reminds. */
static xBool isWanted( MannerKind kind, time_t when )
{
   xBool wanted = kind == MANNER_QUESTIONS || kind == MANNER_REMINDERS;

   for( int i = 0; i < mannerCount; ++i )
      if( manners[ i ].kind == kind && *manners[ i ].topic == 0 && isAt( &manners[ i ], when ) )
         wanted = manners[ i ].wanted;

   return wanted;
}

/* Between which minutes of the day the program can begin by itself. */
static void limitsOf( int *first, int *last )
{
   *first = 60 * FIRST_HOUR;
   *last  = 60 * LAST_HOUR;
   for( int i = 0; i < mannerCount; ++i )
   {
      const Manner *one = &manners[ i ];

      if( one->replaced || !isLimit( one ) )
         continue;
      *first = IIF( one->ends != FULL_DAY, one->ends, *first );
      *last  = IIF( one->begins != 0, one->begins, *last );
   }
}

/* The program says nothing by itself in the evening and at night, nor when the user wants silence. What was said last
 * about this time decides.
 */
static xBool isQuiet( time_t when )
{
   const struct tm *local  = localtime( &when );
   const int        minute = 60 * local->tm_hour + local->tm_min;
   int              first;
   int              last;
   xBool            quiet;

   limitsOf( &first, &last );
   quiet = minute < first || minute >= last;
   for( int i = 0; i < mannerCount && minute >= first && minute < last; ++i )
      if( manners[ i ].kind == MANNER_SILENCE && !manners[ i ].replaced && !isLimit( &manners[ i ] ) &&
          isAt( &manners[ i ], when ) )
         quiet = manners[ i ].wanted;

   return quiet;
}

/* T is returned when the user does not want to be asked about what is in the text, or to be reminded of it. "Nie pytaj
 * mnie o pracę" is also about "pracuję w banku".
 */
static xBool isAvoided( MannerKind kind, const char *text )
{
   char  copy[ 256 ];
   Word  words[ WORDS ];
   int   count = -1;
   xBool found = F;

   for( int i = 0; i < mannerCount && !found; ++i )
   {
      if( manners[ i ].kind != kind || *manners[ i ].topic == 0 || manners[ i ].wanted || manners[ i ].replaced )
         continue;
      if( count < 0 )
      {
         cutText( copy, sizeof( copy ), text, strlen( text ) );
         count = cutWords( copy, words );
      }
      for( int j = 0; j < count && !found; ++j )
      {
         char root[ 80 ];
         char stem[ STEM_BYTES ];

         words[ j ].text[ strcspn( words[ j ].text, ",;?" ) ] = 0;
         stemOf( words[ j ].text, stem );
         found = strcmp( stem, manners[ i ].topic ) == 0;
         if( found || familyOf( words[ j ].text ) >= 0 || !rootOf( words[ j ].text, root, sizeof( root ) ) )
            continue;
         stemOf( root, stem );
         found = strcmp( stem, manners[ i ].topic ) == 0;
      }
   }

   return found;
}

/* ---------------------------------------------------------------------------------------------
   The parts of a sentence
   --------------------------------------------------------------------------------------------- */

/* A sentence that is being understood. Its words are taken away one by one, and the parts are written at
 * the place room. The verb is given when the user has pointed at it, and otherwise it is NULL. A time that
 * comes back, such as "w piątki", is kept apart in repeats, with its days, until it is put behind the
 * object. It is noted in usual that it is asked what is so as a rule.
 */
typedef struct
{
   const AdgMemory *memory;
   Word            *words;
   int              count;
   char            *room;
   const char      *verb;
   Sentence        *to;
   char             repeats[ REPEAT_BYTES ];
   int              days;
   xBool            apart;
   xBool            usual;
   xBool            turned; /* the program was told what to do, see turnManners */
} Reading;

static char *takeText( Reading *in, int from, int until )
{
   return joinWords( &in->room, in->words, from, until );
}

static char *takeConstant( Reading *in, const char *text )
{
   char *start = strcpy( in->room, text );

   in->room += strlen( text ) + 1;

   return start;
}

/* "Kawę" can only be an object. The place of the first such word is returned, or -1. */
static int findObject( const Word *words, int count )
{
   for( int i = 0; i < count; ++i )
      if( !words[ i ].quoted && endsWith( words[ i ].text, "ę" ) && !isOf( &words[ i ], youngWords ) )
         return i;

   return -1;
}

static xBool hasComma( const char *text )
{
   for( const char *c = strpbrk( text, ",;" ); c != NULL; c = strpbrk( c + 1, ",;" ) )
      if( c == text || c[ -1 ] < '0' || c[ -1 ] > '9' || c[ 1 ] < '0' || c[ 1 ] > '9' )
         return T;

   return F;
}

static xBool allOf( const Word *words, int from, int until, const char *list[] )
{
   for( int i = from; i < until; ++i )
      if( !isOf( &words[ i ], list ) )
         return F;

   return T;
}

/* "Ma na imię" is one verb, as "nazywa się" is. */
static xBool isNaming( const Word *words, int count, int at )
{
   return at + 2 < count && isOf( &words[ at ], haveWords ) && !words[ at + 1 ].quoted &&
          adg_compare_text( words[ at + 1 ].text, "na" ) == 0 && adg_compare_text( words[ at + 2 ].text, "imię" ) == 0;
}

static xBool asksHow( const Word *words, int count )
{
   if( count > 2 && isOf( &words[ 0 ], kindAsks ) )
      return isOf( &words[ 1 ], beWords );
   for( int i = 1; i < count && isOf( &words[ 0 ], howWords ); ++i )
      if( isOf( &words[ i ], callWords ) || isNaming( words, count, i ) )
         return T;

   return F;
}

/* T is returned when the word is on the list, also with one of the marks at its end. */
static xBool isMarked( const Word *word, const char *words[], const char *marks )
{
   char         bare[ 32 ];
   const size_t length = strlen( word->text );
   const size_t size   = IIF( length > 0 && strchr( marks, word->text[ length - 1 ] ) != NULL, length - 1, length );

   if( word->quoted || size >= sizeof( bare ) )
      return F;
   memcpy( bare, word->text, size );
   bare[ size ] = 0;

   return among( bare, words );
}

/* Somebody else is quoted after "mówi:", "mówi, że" and "powiedziała mi, że". The number of these
 * words is returned, or 0 when nobody is quoted.
 */
static int countSaid( const Word *words, int count, int at )
{
   int next = at + 1;

   if( next < count && isOf( &words[ at ], sayWords ) && isMarked( &words[ next ], hearWords, ",:" ) )
      ++next;
   else if( !isMarked( &words[ at ], sayWords, ",:" ) )
      return 0;
   if( endsWith( words[ next - 1 ].text, ":" ) )
      return next - at;

   return IIF( next < count && isOf( &words[ next ], thatWords ), next + 1 - at, 0 );
}

/* Only a name can be a source, so "ona", "Ola nie" and "wczoraj Ola" are refused. */
static Saying checkSource( const Word *words, int count )
{
   /* A single capital letter can be a name. */
   if( count == 1 && words[ 0 ].text[ 1 ] == 0 && *words[ 0 ].text >= 'A' && *words[ 0 ].text <= 'Z' )
      return SAYINGS;
   if( isOf( &words[ 0 ], pronounWords ) || isOf( &words[ 0 ], showWords ) )
      return SAY_NO_NAME;
   for( int i = 0; i < count; ++i )
      if( rowOf( &words[ i ], nearDays, 5 ) >= 0 || isOf( &words[ i ], closedWords ) ||
          ( !words[ i ].quoted && hasComma( words[ i ].text ) ) )
         return SAY_COMPLEX;

   return SAYINGS;
}

static void dropStart( const AdgMemory *memory, Word *words, int *count )
{
   if( *count > 2 && isOf( &words[ 0 ], startWords ) && !isVerb( memory, &words[ 1 ] ) )
      removeWords( words, count, 0, 1 );
}

/* T is returned when the sentence begins with a word that asks. In "co piątek chodzę na basen" nothing is asked. */
static xBool beginsAsking( const Word *words, int count )
{
   char ignored[ REPEAT_BYTES ];
   int  days;

   return count > 0 && readRepeat( words, count, 0, &days, ignored ) == 0 &&
          ( isOf( &words[ 0 ], ifWords ) || isOf( &words[ 0 ], whoWords ) || isOf( &words[ 0 ], whatWords ) ||
            isOf( &words[ 0 ], otherWords ) || startsWith( words, count, whenAsks ) > 0 ||
            startsWith( words, count, withAsks ) > 0 || startsWith( words, count, oftenAsks ) > 0 );
}

/* "Ola mówi, że" is taken away from the beginning of a sentence. */
static Saying takeSource( Reading *in )
{
   Word *words = in->words;

   for( int i = 0; i < in->count; )
      if( isOf( &words[ i ], alsoWords ) )
         removeWords( words, &in->count, i, 1 );
      else
         ++i;
   if( in->count > 1 && countSaid( words, in->count, 1 ) == 0 ) /* "A mówi: …" begins with a name */
      dropStart( in->memory, words, &in->count );
   if( beginsAsking( words, in->count ) )
      return SAYINGS;

   for( int i = 1; i < in->count && in->to->source == NULL; ++i )
   {
      const int    said    = countSaid( words, in->count, i );
      const Saying problem = IIF( said > 0, checkSource( words, i ), SAYINGS );

      if( problem != SAYINGS )
         return problem;
      if( said > 0 )
      {
         in->to->source = takeText( in, 0, i );
         removeWords( words, &in->count, 0, i + said );
         dropStart( in->memory, words, &in->count );
      }
   }

   return SAYINGS;
}

/* The time in a sentence is turned into seconds, because it is about what was saved then. */
static xBool takeSaved( Sentence *to )
{
   int64_t first = INT64_MIN;
   int64_t last  = INT64_MAX;
   int64_t ignored;
   char    day[ ADG_DAY_BYTES ];

   if( *to->from != 0 )
   {
      adg_days( to->from, &first, &ignored );
      adg_day_text( first, day );
      if( !adg_day( day, &to->savedFrom, &ignored ) )
         return F;
   }
   if( *to->until != 0 )
   {
      adg_days( to->until, &ignored, &last );
      adg_day_text( last, day );
      if( !adg_day( day, &ignored, &to->savedUntil ) )
         return F;
   }

   return isTimed( to );
}

/* These questions are understood at once: "co wiesz o Ali?", "co zapisano wczoraj?", "co wiedziałeś o Ali
 * 2026-12-24?", "jakie mam plany?" and "co mam do zrobienia?". F is returned for any other sentence.
 */
static xBool takeWhole( Reading *in, Saying *problem )
{
   static const char *aboutWords[] = { "o", "about", NULL };
   Sentence          *to           = in->to;
   Word              *words        = in->words;
   int                size;

   *problem = SAYINGS;
   size     = startsWith( words, in->count, aboutAsks );
   if( startsWith( words, in->count, profileAsks ) == in->count ||
       ( size > 0 && in->count == size + 1 && isOf( &words[ size ], meWords ) ) )
   {
      to->form    = FORM_PROFILE;
      to->subject = takeConstant( in, MYSELF );
      return T;
   }
   if( startsWith( words, in->count, habitAsks ) == in->count )
   {
      to->form    = FORM_HABITS;
      to->subject = takeConstant( in, MYSELF );
      return T;
   }
   if( startsWith( words, in->count, habitOfAsks ) > 0 && startsWith( words, in->count, habitOfAsks ) < in->count )
   {
      to->form    = FORM_HABITS;
      to->subject = takeText( in, startsWith( words, in->count, habitOfAsks ), in->count );
      return T;
   }
   if( size > 0 && size < in->count )
   {
      to->form    = FORM_ABOUT;
      to->subject = takeText( in, size, in->count );
      return T;
   }
   if( startsWith( words, in->count, taskAsks ) == in->count )
   {
      to->form    = FORM_TASKS;
      to->subject = takeConstant( in, MYSELF );
      return T;
   }
   if( ( size = startsWith( words, in->count, planAsks ) ) > 0 )
   {
      removeWords( words, &in->count, 0, size );
      *problem = takeTimes( words, &in->count, 1, to );
      if( *problem == SAYINGS && in->count > 0 )
         *problem = SAY_NOT_UNDERSTOOD;
      if( !isTimed( to ) )
         adg_day_text( todayOf(), to->from );
      to->form    = FORM_DAY;
      to->subject = takeConstant( in, MYSELF );
      return T;
   }

   if( ( size = startsWith( words, in->count, recordAsks ) ) > 0 )
      to->form = FORM_RECORDS;
   else if( ( size = startsWith( words, in->count, knewAsks ) ) > 0 )
      to->form = FORM_KNOWN;
   else
      return F;
   removeWords( words, &in->count, 0, size );

   /* "Co zapisano 2026-12-24 2026-12-28?" is about all the days between them too. */
   if( in->count == 2 && readTime( words, 2, 0, -1, F, &( Span ){ "", "" } ) == 1 && isDigit( *words[ 1 ].text ) )
   {
      Span span = { "", "" };

      readTime( words, 2, 0, -1, F, &span );
      strcpy( to->from, span.from );
      if( readTime( words, 2, 1, -1, F, &span ) == 1 )
         in->count = 0;
      strcpy( to->until, span.until );
   }
   else
      *problem = takeTimes( words, &in->count, -1, to );
   if( *problem == SAYINGS && !takeSaved( to ) )
      *problem = SAY_NO_TIME;
   if( *problem == SAYINGS && to->form == FORM_KNOWN && in->count > 1 && isOf( &words[ 0 ], aboutWords ) )
   {
      to->form    = FORM_ABOUT;
      to->subject = IIF( in->count == 2 && isOf( &words[ 1 ], meWords ), takeConstant( in, MYSELF ),
                         takeText( in, 1, in->count ) );
   }
   else if( *problem == SAYINGS && in->count > 0 )
      *problem = SAY_NOT_UNDERSTOOD;
   if( to->form != FORM_RECORDS )
      to->savedFrom = INT64_MIN;

   return T;
}

/* The person and the time behind a record are read as they are written by putRecord: z "Anną", od 2020 do
 * 2024, 2027-01-03. T is returned when nothing else is left.
 */
static xBool takeTail( const Word *words, int count, int at, Sentence *to )
{
   int64_t first;
   int64_t last;

   if( at + 1 < count && isOf( &words[ at ], withWords ) &&
       strlen( words[ at ].text ) + strlen( words[ at + 1 ].text ) + 2 <= WITH_BYTES )
   {
      char *room = to->with;

      joinWords( &room, words, at, at + 2 );
      at += 2;
   }
   if( at + 1 == count && !words[ at ].quoted && adg_days( words[ at ].text, &first, &last ) )
   {
      strcpy( to->from, words[ at ].text );
      strcpy( to->until, words[ at++ ].text );
   }
   if( at + 1 < count && isOf( &words[ at ], sinceWords ) && !words[ at + 1 ].quoted &&
       adg_days( words[ at + 1 ].text, &first, &last ) )
   {
      strcpy( to->from, words[ at + 1 ].text );
      at += 2;
   }
   if( at + 1 < count && isOf( &words[ at ], untilWords ) && !words[ at + 1 ].quoted &&
       adg_days( words[ at + 1 ].text, &first, &last ) )
   {
      strcpy( to->until, words[ at + 1 ].text );
      at += 2;
   }

   return at == count;
}

/* A sentence where every word is one part: subject, "nie" when it is denied, relation, object, and then
 * the person and the time. Longer parts are written in quotes. F is returned when it is another sentence.
 */
static xBool takeStrict( Reading *in )
{
   Sentence    *to       = in->to;
   const Word  *words    = in->words;
   const int    who      = IIF( in->count > 2 && isOf( &words[ 0 ], notWords ) &&
                                   beginsWith( words[ 1 ].text, wholeWords ), 1, 0 ); /* nie "każdy pies" */
   const xBool  denied   = who + 1 < in->count && isOf( &words[ who + 1 ], notWords );
   const xBool  positive = who == 0 && !denied;
   const int    at       = who + 1 + denied;
   const xBool  whole    = at + 1 < in->count && *words[ at + 1 ].text != 0;
   xBool        taken    = at < in->count && *words[ who ].text != 0 && *words[ at ].text != 0 &&
                 !( who > 0 && denied );
   const xBool  empty    = taken && takeTail( words, in->count, at + 1, to );

   if( taken && !empty )
   {
      *to->from  = 0;
      *to->until = 0;
      *to->with  = 0;
      taken      = whole && rowOf( &words[ at + 1 ], nearDays, 5 ) < 0 && takeTail( words, in->count, at + 2, to );
   }
   if( !taken )
   {
      *to->from  = 0;
      *to->until = 0;
      *to->with  = 0;
      return F;
   }
   to->positive = positive;
   to->subject  = takeText( in, who, who + 1 );
   to->relation = takeText( in, at, at + 1 );
   to->object   = IIF( empty, takeConstant( in, "" ), takeText( in, at + 1, at + 2 ) );
   to->whole    = T;

   return T;
}

/* "Nie każdy pies lubi spacery" denies that every dog likes them, and it is saved in this way. "Każdy pies nie lubi
 * kąpieli" says more: żaden pies nie lubi kąpieli. So does "wszystkie psy nie lubią kąpieli", which is the same as
 * "psy nie lubią kąpieli".
 */
static Saying takeKind( Reading *in, int *at, xBool denied )
{
   static char  none[ 3 ][ 8 ] = { "Żaden", "Żadna", "Żadne" };
   Sentence    *to             = in->to;
   Word        *words          = in->words;

   if( denied && !to->positive )
      return SAY_COMPLEX;
   if( denied )
      to->positive = F;
   else if( !to->positive && *at > 0 && !words[ 0 ].quoted )
      for( int i = 0; i < 5; ++i )
      {
         if( adg_compare_text( words[ 0 ].text, wholeWords[ i ] ) != 0 )
            continue;
         if( i < 3 )
            words[ 0 ].text = none[ i ];
         else if( *at == 1 )
            return SAY_COMPLEX;
         else
         {
            removeWords( words, &in->count, 0, 1 );
            --*at;
         }
         break;
      }

   return SAYINGS;
}

/* In "żaden pies nie lubi kąpieli" the word "nie" denies nothing, because it has to stand there. It is a part of the
 * relation, so the whole sentence can be confirmed and denied like any other.
 */
static void takeNone( Reading *in )
{
   Sentence   *to       = in->to;
   const char *relation = to->relation;

   if( to->subject == NULL || relation == NULL || !beginsWith( to->subject, noneWords ) )
      return;
   to->relation   = takeConstant( in, notWords[ 0 ] );
   in->room[ -1 ] = ' ';
   takeConstant( in, relation );
   to->positive   = T;
}

/* The words that are not needed are left out, and it is noted what they mean. */
static Saying takeMarks( Reading *in, int side )
{
   Word *words = in->words;

   for( int i = 0; i < in->count; )
   {
      xBool guess = isOf( &words[ i ], guessWords );

      for( int j = 1; !guess && i == 0 && j < in->count && isOf( &words[ 0 ], mayWords ); ++j )
         guess = isVerb( in->memory, &words[ j ] );
      in->to->guess   = in->to->guess || guess;
      in->to->changed = in->to->changed || isOf( &words[ i ], butWords );
      if( isOf( &words[ i ], vagueWords ) && side >= 0 && in->to->form == FORM_STATEMENT && !isTimed( in->to ) )
         return SAY_NO_TIME;
      if( guess || isOf( &words[ i ], butWords ) || isOf( &words[ i ], nowWords ) || isOf( &words[ i ], vagueWords ) )
         removeWords( words, &in->count, i, 1 );
      else
         ++i;
   }

   return SAYINGS;
}

/* A time that comes back is taken out of the words, wherever it stands, so "co piątek chodzę na basen" and "chodzę na
 * basen w piątki" are one statement. "Zwykle" says nothing more beside it, nor in a question.
 */
static void takeRepeats( Reading *in )
{
   Word       *words = in->words;
   const xBool asks  = in->to->form == FORM_QUESTION || beginsAsking( words, in->count );

   for( int i = 0; i < in->count && !in->apart; ++i )
   {
      int size;

      /* "Co rano jem?" asks what, and "co rano jem owsiankę" says when. */
      if( i == 0 && in->to->form == FORM_QUESTION && in->count > 1 && isOf( &words[ 0 ], eachWords ) &&
          rowOf( &words[ 1 ], dayParts, 3 ) >= 0 )
         continue;
      size      = readRepeat( words, in->count, i, &in->days, in->repeats );
      in->apart = size > 0;
      removeWords( words, &in->count, i, size );
   }
   for( int i = 0; i < in->count && ( asks || in->apart ); )
      if( isOf( &words[ i ], usualWords ) )
      {
         removeWords( words, &in->count, i, 1 );
         in->usual = T;
      }
      else
         ++i;
}

/* "O 10", "rano" and "latem" are moved behind the other words. Before the verb they stay when there is nothing
 * else: Rano jest zimno.
 */
static void moveHours( Reading *in, int *at )
{
   Word       *words = in->words;
   int         end   = in->count;
   const xBool alone = isFirstPerson( words[ *at ].text ) || isFirstPlural( words[ *at ].text ) ||
                       isFormOf( in->memory, words[ *at ].text, eventVerbs ); /* nobody has to be named */

   for( int i = 0; i < end; )
   {
      int  size = startsWith( words + i, end - i, hourPhrases );
      Word moved[ 3 ];

      if( size == 0 && i + 1 < end && isOf( &words[ i ], atWords ) && !words[ i + 1 ].quoted &&
          ( isOf( &words[ i + 1 ], hourWords ) ||
            ( isDigit( *words[ i + 1 ].text ) && atoi( words[ i + 1 ].text ) < 25 &&
              strspn( words[ i + 1 ].text, "0123456789:." ) == strlen( words[ i + 1 ].text ) &&
              endsPhrase( words, end, i + 2 ) ) ) )
         size = 2;
      if( size == 0 || size > 3 || i + size == end || ( i < *at && size == *at && !alone ) )
      {
         i += IIF( size > 0, size, 1 );
         continue;
      }
      memcpy( moved, words + i, ( size_t )size * sizeof( Word ) );
      memmove( words + i, words + i + size, ( size_t )( in->count - i - size ) * sizeof( Word ) );
      memcpy( words + in->count - size, moved, ( size_t )size * sizeof( Word ) );
      makeSmall( words[ in->count - size ].text );
      *at -= IIF( i < *at, size, 0 );
      end -= size;
   }
}

/* The time that was taken out is put behind the object, and only the hour stays behind it: na basen w piątki o 18. */
static void addRepeats( Reading *in, int *at )
{
   if( !in->apart || in->count >= WORDS )
      return;
   in->words[ in->count++ ] = ( Word ){ in->repeats, T };
   in->apart                = F;
   moveHours( in, at );
}

/* The verb is found, and "nie", "się", "już" and "bardzo" are taken away. Its place is put in place. */
static Saying takeVerb( Reading *in, int *place )
{
   Sentence *to     = in->to;
   Word     *words  = in->words;
   xBool     self   = F;
   xBool     naming = F;
   int       at     = findVerb( in->memory, words, in->count, in->verb );
   int       will   = 0; /* the place of the other verb after "będę" */

   if( at == -2 )
      return SAY_COMPLEX;
   if( at < 0 && to->form != FORM_STATEMENT )
      return SAY_NO_VERB_ASKED;
   if( at < 0 )
      return IIF( in->count > 2 || ( in->count + in->apart > 1 && isFirstPerson( words[ 0 ].text ) ), SAY_NO_VERB,
                  SAY_NOT_UNDERSTOOD );

   /* "Będę się uczyć" */
   if( isOf( &words[ at ], willWords ) )
   {
      will = at + 1 + ( at + 2 < in->count && isOf( &words[ at + 1 ], selfWords ) );
      if( will < in->count && !words[ will ].quoted &&
          ( isInfinitive( words[ will ].text ) || isVerb( in->memory, &words[ will ] ) ) )
      {
         self = will == at + 2;
         if( self )
            removeWords( words, &in->count, at + 1, 1 );
         will = at + 1;
      }
      else
         will = 0;
   }

   /* In "Chcę nauczyć się pływać" the word "się" belongs to another verb. */
   for( int i = 0; i < at; ++i )
      if( isOf( &words[ i ], selfWords ) )
      {
         removeWords( words, &in->count, i, 1 );
         --at;
         will -= IIF( will > 0, 1, 0 );
         self  = T;
      }
   {
      const int next = IIF( will > 0, will, at ) + 1;

      if( !self && next < in->count && isOf( &words[ next ], selfWords ) &&
          !( will == 0 && next + 1 < in->count && endsWith( words[ next + 1 ].text, "ć" ) ) )
      {
         removeWords( words, &in->count, next, 1 );
         self = T;
      }
   }
   if( !self && isNaming( words, in->count, at ) )
   {
      removeWords( words, &in->count, at + 1, 2 );
      naming = T;
   }

   if( at > 0 && isOf( &words[ at - 1 ], notWords ) )
   {
      removeWords( words, &in->count, --at, 1 );
      will        -= IIF( will > 0, 1, 0 );
      to->positive = F;

      /* "Już nie lubi" and "nie lubi już" mean the same. */
      for( int i = at - 1; i <= at + 1; i += 2 )
         if( will == 0 && i >= 0 && i < in->count && isOf( &words[ i ], alreadyWords ) )
         {
            removeWords( words, &in->count, i, 1 );
            at          -= IIF( i < at, 1, 0 );
            to->changed  = T;
            break;
         }
   }
   else if( at + 1 < in->count && !words[ at + 1 ].quoted &&
            ( strcmp( words[ at + 1 ].text, "not" ) == 0 ||
              ( isOf( &words[ at ], isWords ) && isOf( &words[ at + 1 ], notWords ) ) ) )
   {
      removeWords( words, &in->count, at + 1, 1 );
      to->positive = F;
   }

   /* "Ala już wróciła" says as much as "Ala wróciła". */
   for( int i = 0; to->positive && i < in->count; )
      if( isOf( &words[ i ], alreadyWords ) )
      {
         removeWords( words, &in->count, i, 1 );
         at   -= IIF( i < at, 1, 0 );
         will -= IIF( i < will, 1, 0 );
      }
      else
         ++i;

   /* Who likes something very much likes it, but "nie bardzo lubi" is not the same as "nie lubi". */
   if( at > 0 && isOf( &words[ at - 1 ], veryWords ) && !( at > 1 && isOf( &words[ at - 2 ], notWords ) ) )
   {
      removeWords( words, &in->count, --at, 1 );
      will -= IIF( will > 0, 1, 0 );
   }

   /* "Głowa mnie boli" */
   if( at > 0 && will == 0 && isOf( &words[ at - 1 ], meWords ) )
   {
      const Word verb = words[ at ];

      words[ at ]     = words[ at - 1 ];
      words[ at - 1 ] = verb;
      makeSmall( words[ at-- ].text );
   }

   if( at == 0 && !words[ 0 ].quoted )
      makeSmall( words[ 0 ].text );
   to->relation = takeText( in, at, at + 1 );
   if( self || naming )
   {
      in->room[ -1 ] = ' ';
      takeConstant( in, IIF( self, selfWords[ 0 ], "na imię" ) );
   }
   if( will > 0 )
   {
      in->room[ -1 ] = ' ';
      takeText( in, will, will + 1 );
      removeWords( words, &in->count, will, 1 );
   }
   *place = at;

   return SAYINGS;
}

/* T is returned when nothing is said without an object. "Mecz był wczoraj" says when it was. */
static xBool needsObject( const Reading *in )
{
   const char *relation = in->to->relation;

   return isFormOf( in->memory, relation, objectVerbs ) && !( isTimed( in->to ) && isBeing( in->memory, relation ) );
}

/* "Kto lubi kawę?" */
static Saying takeWho( Reading *in, int at )
{
   Sentence *to = in->to;

   if( at > 0 || ( at + 1 == in->count && needsObject( in ) ) )
      return SAY_NOT_UNDERSTOOD;
   addRepeats( in, &at );
   to->object = IIF( at + 1 < in->count, takeText( in, at + 1, in->count ), takeConstant( in, "" ) );

   /* "Who is Jan?" and "kto to jest Jan?" ask about Jan, when it is known what he is. */
   if( isOf( &in->words[ at ], beWords ) && adg_find( in->memory, NULL, NULL, to->relation, to->object ) == NULL &&
       adg_find( in->memory, NULL, to->object, to->relation, NULL ) != NULL )
   {
      to->subject = to->object;
      to->object  = NULL;
   }

   return SAYINGS;
}

/* "Co lubi Ala?" and "gdzie są klucze?" */
static Saying takeWhat( Reading *in, int at )
{
   const AdgMemory *memory = in->memory;
   Sentence        *to     = in->to;
   Word            *words  = in->words;
   const xBool      mine   = isFirstPerson( words[ at ].text );
   char            *rest   = NULL;

   if( at > 0 && at + 1 < in->count )
      return SAY_NOT_UNDERSTOOD;
   if( in->count > 1 )
      rest = takeText( in, IIF( at > 0, 0, 1 ), IIF( at > 0, at, in->count ) );
   if( mine && rest != NULL && adg_compare_text( rest, MYSELF ) != 0 )
      return SAY_NOT_UNDERSTOOD;
   if( !mine && rest == NULL && !isFirstPlural( words[ at ].text ) )
      return SAY_NOT_UNDERSTOOD;

   /* "Co lubi Ala?" and "Co jest zdrowe?" are told apart by what is known, and "w szufladzie"
    * is never a name.
    */
   if( rest == NULL )
      to->subject = takeConstant( in, IIF( mine, MYSELF, OURSELVES ) );
   else if( adg_find( memory, NULL, rest, to->relation, NULL ) == NULL &&
            ( isOf( &words[ IIF( at > 0, 0, 1 ) ], closedWords ) ||
              adg_find( memory, NULL, NULL, to->relation, rest ) != NULL ) )
      to->object = rest;
   else
      to->subject = rest;

   /* "Jakie jest hasło?" is answered by "hasło to banan". */
   if( to->subject != NULL && isOf( &words[ at ], beWords ) &&
       adg_find( memory, NULL, to->subject, to->relation, NULL ) == NULL &&
       adg_find( memory, NULL, to->subject, isWords[ 0 ], NULL ) != NULL )
      to->relation = takeConstant( in, isWords[ 0 ] );

   /* "Co jem w piątki?" and "gdzie zwykle jestem?" */
   if( to->subject != NULL && ( in->usual || in->apart ) )
      to->form = FORM_HABITS;

   return SAYINGS;
}

/* T is returned for a word that says with whom: Anną, mamą, moim. */
static xBool isCompany( const Word *word )
{
   static const char *ends[] = { "ą", "em", "im", "ym", "mi", NULL };

   if( isOf( word, companyWords ) || isOf( word, ownWords ) )
      return T;
   for( int i = 0; ends[ i ] != NULL && !word->quoted && isCapital( word->text ); ++i )
      if( endsWith( word->text, ends[ i ] ) )
         return T;

   return F;
}

/* "Z Anną" is taken away from behind the verb. It stays when there is no other object, because then it is
 * the matter itself: Mieszkam z Anną.
 */
static void takeCompany( Reading *in, int at )
{
   Word *words = in->words;

   for( int i = at + 1; i < in->count && *in->to->with == 0; ++i )
   {
      const xBool english = adg_compare_text( words[ i ].text, "with" ) == 0;
      int         until   = i + 1;
      size_t      size    = strlen( words[ i ].text ) + 1;
      xBool       named   = F;
      char       *room    = in->to->with;

      if( !isOf( &words[ i ], withWords ) )
         continue;
      while( until < in->count && ( isCompany( &words[ until ] ) || ( english && isCapital( words[ until ].text ) ) ||
                                    ( named && until + 1 < in->count && isOf( &words[ until ], andWords ) &&
                                      isCompany( &words[ until + 1 ] ) ) ) )
      {
         named  = named || !( isOf( &words[ until ], ownWords ) || isOf( &words[ until ], andWords ) );
         size  += strlen( words[ until++ ].text ) + 1;
      }
      if( !named || size > WITH_BYTES || in->count - ( until - i ) <= at + 1 )
         continue;
      joinWords( &room, words, i, until );
      removeWords( words, &in->count, i, until - i );
   }
}

/* In "w domu mam kota" the words before the verb belong to the object. They are moved behind it. */
static void moveObject( Reading *in, int *at )
{
   Word       *words  = in->words;
   const int   start  = IIF( isOf( &words[ 0 ], ownNames ), 1, 0 );
   const int   before = *at - start;
   const int   behind = in->count - *at - 1;
   const xBool first  = findObject( words + start, before ) >= 0;
   Word        moved[ WORDS ];
   Word        verb   = words[ *at ];

   if( before <= 0 )
      return;
   if( isOf( &words[ start ], closedWords ) || isOf( &words[ start ], placeWords ) )
      makeSmall( words[ start ].text );

   /* "Kawę piję rano" and "latem jadę nad morze" */
   memcpy( moved, words + IIF( first, start, *at + 1 ), ( size_t )IIF( first, before, behind ) * sizeof( Word ) );
   memcpy( moved + IIF( first, before, behind ), words + IIF( first, *at + 1, start ),
           ( size_t )IIF( first, behind, before ) * sizeof( Word ) );
   words[ start ] = verb;
   memcpy( words + start + 1, moved, ( size_t )( before + behind ) * sizeof( Word ) );
   *at = start;
}

/* In "wczoraj padał deszcz" the subject stands behind the verb. In a question it is divided from the object
 * by what is known: Kiedy wraca Ala z Krakowa?
 */
static Saying takeBehind( Reading *in )
{
   Sentence *to    = in->to;
   Word     *words = in->words;
   int       start = 1;
   int       end;
   char      name[ 256 ];

   /* "Zaczął padać śnieg" */
   if( in->count > 2 && !words[ 1 ].quoted && isInfinitive( words[ 1 ].text ) )
   {
      const char *first = to->relation;

      to->relation = takeConstant( in, first );
      in->room[ -1 ] = ' ';
      takeText( in, 1, 2 );
      removeWords( words, &in->count, 1, 1 );
   }
   start += in->count > 1 && isOf( &words[ 1 ], meWords );
   end    = in->count;
   if( start >= in->count )
      return SAY_NOT_UNDERSTOOD;
   if( isOf( &words[ start ], showWords ) || ( start + 1 == end && isOf( &words[ start ], pronounWords ) ) )
      return SAY_NO_NAME;
   for( int until = end; until > start && end == in->count; --until )
   {
      size_t size = 0;

      for( int i = start; i < until; ++i )
         size += ( size_t )snprintf( name + size, sizeof( name ) - size, "%s%s", IIF( i > start, " ", "" ),
                                     words[ i ].text );
      if( size >= sizeof( name ) )
         continue;
      if( adg_find( in->memory, NULL, name, NULL, NULL ) != NULL )
      {
         end = until;
         break;
      }
   }
   if( end == in->count && adg_find( in->memory, NULL, name, NULL, NULL ) == NULL )
      for( int i = in->count - 1; i > start; --i )
         if( ( isOf( &words[ i ], closedWords ) && !isOf( &words[ i ], andWords ) ) ||
             startsWith( words + i, in->count - i, hourPhrases ) > 0 )
            end = i;
   if( isOf( &words[ start ], closedWords ) )
      return SAY_NOT_UNDERSTOOD;

   to->subject = takeText( in, start, end );
   if( start > 1 || end < in->count )
   {
      const Word me = words[ 1 ];

      /* "Boli mnie głowa od rana" */
      if( start > 1 )
         words[ --end ] = me;
      to->object = takeText( in, end, in->count );
   }

   return SAYINGS;
}

/* A statement, or a question that has the parts of a statement. */
static Saying takeStatement( Reading *in, int at )
{
   Sentence   *to    = in->to;
   Word       *words = in->words;
   const xBool mine  = isFirstPerson( words[ at ].text );
   const xBool ours  = isFirstPlural( words[ at ].text );
   const xBool asks  = to->form == FORM_WHEN || to->form == FORM_WITH || to->form == FORM_HABITS;

   /* "W szufladzie są baterie" begins with the place. */
   if( !mine && !ours && at > 1 && at + 1 < in->count && isOf( &words[ 0 ], placeWords ) &&
       ( isOf( &words[ at ], stayWords ) || isBeing( in->memory, to->relation ) ) &&
       !isOf( &words[ at - 1 ], closedWords ) && !isOf( &words[ at + 1 ], closedWords ) )
   {
      makeSmall( words[ 0 ].text );
      to->object  = takeText( in, 0, at );
      to->subject = takeText( in, at + 1, in->count );
      return IIF( isOf( &words[ at + 1 ], showWords ) ||
                     ( at + 2 == in->count && isOf( &words[ at + 1 ], pronounWords ) ),
                  SAY_NO_NAME, SAYINGS );
   }

   if( ( mine || ours ) && at > 0 )
   {
      char *name = takeText( in, 0, at );

      if( adg_find( in->memory, NULL, name, NULL, NULL ) == NULL )
         moveObject( in, &at );
   }
   addRepeats( in, &at );
   if( to->positive )
      takeCompany( in, at );

   if( at == 0 && ( mine || ours ) )
   {
      if( to->source != NULL ) /* in "Ola mówi, że lubi herbatę" and "Ola mówi: lubię herbatę" nobody is named */
         return SAY_NO_NAME;
      to->subject = takeConstant( in, IIF( mine, MYSELF, OURSELVES ) );
   }
   else if( at == 0 )
   {
      Saying problem;

      if( to->form == FORM_STATEMENT && !isFormOf( in->memory, to->relation, eventVerbs ) &&
          !( isTimed( to ) && isBeing( in->memory, to->relation ) ) )
         return IIF( to->source != NULL, SAY_NO_NAME, SAY_NOT_UNDERSTOOD );
      problem = takeBehind( in );
      if( problem != SAYINGS )
         return problem;
   }
   else
   {
      /* A single capital letter can be a name, and "I" is the user in English. */
      const xBool letter = at == 1 && words[ 0 ].text[ 1 ] == 0 && *words[ 0 ].text >= 'A' && *words[ 0 ].text <= 'Z';

      if( ( at == 1 && isOf( &words[ 0 ], pronounWords ) ) || ( at > 1 && isOf( &words[ 0 ], showWords ) ) )
         return SAY_NO_NAME;
      if( !letter && ( isOf( &words[ 0 ], closedWords ) || isOf( &words[ at - 1 ], closedWords ) ) )
         return SAY_NOT_UNDERSTOOD;
      to->subject = takeText( in, 0, at );
      if( to->source != NULL && adg_compare_text( to->subject, MYSELF ) == 0 )
         return SAY_NO_NAME;
   }

   if( at + 1 < in->count && ( at > 0 || mine || ours ) )
   {
      if( at + 2 == in->count && isOf( &words[ at + 1 ], pronounWords ) )
         return SAY_NO_NAME;
      if( allOf( words, at + 1, in->count, closedWords ) && !isOf( &words[ at + 1 ], meWords ) &&
          !( at + 2 == in->count && words[ at + 1 ].text[ 1 ] == 0 ) )
         return SAY_NOT_UNDERSTOOD;
      to->object = takeText( in, at + 1, in->count );
   }
   if( findObject( words, at ) >= 0 )
   {
      char *first = to->subject;

      /* "Kawę lubi Ala" and "moją siostrę boli głowa" begin with the object, but in "Ala kawę lubi"
       * both are before the verb and cannot be told apart.
       */
      for( int i = 0; i < findObject( words, at ); ++i )
         if( !endsWith( words[ i ].text, "ą" ) )
            return SAY_NOT_UNDERSTOOD;
      if( to->object == NULL )
         return SAY_NOT_UNDERSTOOD;
      to->subject = to->object;
      to->object  = first;
   }
   if( to->object == NULL && ( !asks || to->form == FORM_HABITS ) )
   {
      if( needsObject( in ) && to->form == FORM_STATEMENT )
         return SAY_NOT_UNDERSTOOD;
      if( !needsObject( in ) )
         to->object = takeConstant( in, "" );
   }

   /* "Boli mnie głowa" will not be true tomorrow. */
   if( to->form == FORM_STATEMENT && !isTimed( to ) && !isPast( to->relation ) &&
       isFormOf( in->memory, to->relation, todayVerbs ) )
   {
      adg_day_text( todayOf(), to->from );
      strcpy( to->until, to->from );
   }

   return SAYINGS;
}

/* "Co robię jutro?" and "co było w piątek?" ask for a list, and so do "co mam kupić?" and "co robię w piątki?". F is
 * returned for any other question.
 */
static xBool takeList( Reading *in )
{
   Sentence *to    = in->to;
   Word     *words = in->words;
   int       count = in->count;
   int       at    = -1;
   xBool     usual = in->usual || in->apart;
   xBool     duty;
   Word      others[ WORDS ];

   if( adg_compare_text( to->asks, "co" ) != 0 && adg_compare_text( to->asks, "what" ) != 0 )
      return F;
   memcpy( others, words, ( size_t )count * sizeof( Word ) );
   for( int i = 0; i < count; )
      if( isOf( &others[ i ], selfWords ) )
         removeWords( others, &count, i, 1 );
      else
         ++i;
   duty = count > 1 && !others[ count - 1 ].quoted && isInfinitive( others[ count - 1 ].text );
   usual = usual && !duty;
   if( !duty && !isTimed( to ) && !usual )
      return F;
   if( !duty && ( count == 0 || ( count == 1 && isOf( &others[ 0 ], dayWords ) ) ) )
   {
      to->form    = IIF( usual, FORM_HABITS, FORM_DAY );
      to->subject = IIF( usual, takeConstant( in, MYSELF ), NULL );
      return T;
   }

   for( int i = 0; i < count - ( int )duty && at < 0; ++i )
      if( !others[ i ].quoted && isFormOf( in->memory, others[ i ].text, IIF( duty, dutyVerbs, doVerbs ) ) )
         at = i;
   if( at < 0 )
      return F;
   if( duty && !isOf( &others[ count - 1 ], anyDuties ) )
      to->object = joinWords( &in->room, others, count - 1, count );
   if( duty )
      --count;
   if( isFirstPerson( others[ at ].text ) || isFirstPlural( others[ at ].text ) )
      to->subject = takeConstant( in, MYSELF );
   else if( count > 1 )
   {
      removeWords( others, &count, at, 1 );
      to->subject = joinWords( &in->room, others, 0, count );
   }
   else
      return F;
   to->form = IIF( duty && ( !isTimed( to ) || to->object != NULL ), FORM_TASKS,
                   IIF( usual, FORM_HABITS, FORM_DAY ) );

   return T;
}

/* The tense of the verb is found before the times are taken away, because "w piątek" depends on it. It is less
 * than 0 for the past and more than 0 for what is only going to be.
 */
static int sideOf( const Reading *in )
{
   Word     words[ WORDS ];
   Sentence ignored = NO_SENTENCE;
   int      count   = in->count;
   int      at;

   memcpy( words, in->words, ( size_t )count * sizeof( Word ) );
   takeTimes( words, &count, 1, &ignored );
   at = findVerb( in->memory, words, count, in->verb );
   for( int i = 0; i < count && at < 0; ++i )
      if( isOf( &words[ i ], dayWords ) )
         at = i;
   if( at < 0 )
      return 0;

   return IIF( isPast( words[ at ].text ), -1, IIF( isOf( &words[ at ], willWords ), 1, 0 ) );
}

/* "Chleb, masło i mleko" behind a verb is turned into "chleb i masło i mleko". */
static void joinItems( Reading *in )
{
   static char and[] = "i";
   Word       *words = in->words;
   const int   last  = in->count - 1 - IIF( in->count > 2 && isOf( &words[ in->count - 2 ], andWords ), 2, 0 );
   int         first = last;

   while( first > 0 && !words[ first - 1 ].quoted && strlen( words[ first - 1 ].text ) > 1 &&
          endsWith( words[ first - 1 ].text, "," ) )
      --first;
   if( first < 1 || first == last || in->count + last - first > WORDS ||
       !( isInfinitive( words[ first - 1 ].text ) || isVerbAt( in->memory, words, first - 1 ) ) )
      return;
   for( int i = last - 1; i >= first; --i )
   {
      words[ i ].text[ strlen( words[ i ].text ) - 1 ] = 0;
      memmove( words + i + 2, words + i + 1, ( size_t )( in->count++ - i - 1 ) * sizeof( Word ) );
      words[ i + 1 ] = ( Word ){ and, F };
   }
}

/* "Trzeba kupić mleko", "mam do kupienia mleko" and "mam mleko do kupienia" are turned into "muszę kupić mleko" and
 * "mam kupić mleko".
 */
static void turnDuties( Reading *in )
{
   static const char *needWords[]    = { "trzeba", NULL };
   static const char *duties[][ 2 ] = {
      { "zrobienia", "zrobić" },       { "załatwienia", "załatwić" },   { "kupienia", "kupić" },
      { "napisania", "napisać" },      { "przeczytania", "przeczytać" }, { "oddania", "oddać" },
      { "zapłacenia", "zapłacić" },    { "naprawienia", "naprawić" },   { "posprzątania", "posprzątać" },
      { "wysłania", "wysłać" },        { "odebrania", "odebrać" },      { "sprawdzenia", "sprawdzić" },
      { "ugotowania", "ugotować" },    { "wyprania", "wyprać" },        { "umycia", "umyć" },
      { "skończenia", "skończyć" } };
   static char        must[]         = "muszę";
   Word              *words          = in->words;
   int                own            = -1;

   for( int i = 0; i < in->count; ++i )
   {
      if( i + 1 < in->count && isOf( &words[ i ], needWords ) && isInfinitive( words[ i + 1 ].text ) )
         words[ i ].text = must;
      if( own < 0 && isOf( &words[ i ], haveWords ) )
         own = i;
      for( size_t j = 0; own >= 0 && i > own + 1 && j < sizeof( duties ) / sizeof( *duties ); ++j )
         if( isOf( &words[ i - 1 ], untilWords ) && !words[ i ].quoted &&
             adg_compare_text( words[ i ].text, duties[ j ][ 0 ] ) == 0 )
         {
            Word verb = words[ i ];

            strcpy( verb.text, duties[ j ][ 1 ] );
            removeWords( words, &in->count, i - 1, 1 );
            memmove( words + own + 2, words + own + 1, ( size_t )( i - own - 2 ) * sizeof( Word ) );
            words[ own + 1 ] = verb;
            return;
         }
   }
}

/* "Zadzwoniła" gives "zadzwonić", and "poszedł" gives "pójść". F is returned when it is not known how. */
static xBool makeInfinitive( const char *past, char *to, size_t size )
{
   static const char *ends[][ 2 ] = {
      { "iała", "ieć" }, { "iał", "ieć" }, { "ślała", "śleć" }, { "ślał", "śleć" }, { "jrzała", "jrzeć" },
      { "jrzał", "jrzeć" }, { "ęła", "ąć" }, { "ął", "ąć" }, { "ała", "ać" }, { "ał", "ać" }, { "iła", "ić" },
      { "ił", "ić" }, { "yła", "yć" }, { "ył", "yć" }, { "uła", "uć" }, { "uł", "uć" } };
   const int          row   = familyOf( past );
   size_t             most  = 0;

   *to = 0;
   for( const char *at = IIF( row >= 0, families[ row ], "" ); *at != 0; at += strspn( at, " " ) )
   {
      const size_t length = strcspn( at, " " );
      size_t       same   = 0;
      char         form[ 32 ];

      cutText( form, sizeof( form ), at, length );
      at += length;
      while( past[ same ] != 0 && past[ same ] == form[ same ] )
         ++same;
      if( !isInfinitive( form ) || ( *to != 0 && same < most ) )
         continue;
      cutText( to, size, form, strlen( form ) );
      most = same;
   }
   for( size_t i = 0; i < sizeof( ends ) / sizeof( *ends ) && *to == 0; ++i )
      if( endsWith( past, ends[ i ][ 0 ] ) && strlen( past ) < size )
         snprintf( to, size, "%.*s%s", ( int )( strlen( past ) - strlen( ends[ i ][ 0 ] ) ), past, ends[ i ][ 1 ] );

   return *to != 0;
}

/* F is returned when there is no more room for a word. */
static xBool insertWord( Reading *in, int at, char *text )
{
   if( in->count >= WORDS )
      return F;
   memmove( in->words + at + 1, in->words + at, ( size_t )( in->count++ - at ) * sizeof( Word ) );
   in->words[ at ] = ( Word ){ text, F };

   return T;
}

static const char *pleaseWords[] = { "proszę", "please", NULL };

/* T is returned for a request to be reminded: przypomnij mi jutro o lekarzu. */
static xBool isReminder( const char *text )
{
   static const char *remindWords[] = { "przypomnij", "remind", NULL };
   const char        *ends          = " ,\t\r\n";
   char               first[ 32 ];

   cutText( first, sizeof( first ), text, strcspn( text, ends ) );
   if( among( first, pleaseWords ) )
   {
      text += strcspn( text, ends );
      text += strspn( text, ends );
      cutText( first, sizeof( first ), text, strcspn( text, ends ) );
   }

   return among( first, remindWords );
}

/* "Przypomnij mi jutro, żeby zadzwonić do mamy" and "przypomnij mi jutro, żebym zadzwoniła do mamy" are turned into
 * "jutro muszę zadzwonić do mamy", and "przypomnij mi jutro o lekarzu" into "jutro muszę pamiętać o lekarzu". From
 * "przypomnij mi, że jutro mam wizytę" only the sentence at the end is left.
 */
static Saying turnReminder( Reading *in )
{
   static const char *whomWords[]  = { "mi", "mnie", "nam", "me", "us", NULL };
   static const char *thatWords[]  = { "że", "that", NULL };
   static const char *linkWords[]  = { "żeby", "aby", "by", "żebym", "abym", "bym", NULL };
   static const char *aboutWords[] = { "o", "about", NULL };
   static char        must[]       = "muszę";
   static char        keepIt[]     = "pamiętać";
   static char        mine[]       = "I";
   static char        need[]       = "need";
   static char        toDo[]       = "to";
   static char        remember[]   = "remember";
   static char        verbs[ EXAMPLES ][ 64 ];
   Word              *words        = in->words;
   int                from         = -1;
   int                at           = -1;
   int                put          = 0;
   xBool              english;

   if( in->count > 1 && !words[ 0 ].quoted )
   {
      char *comma = strchr( words[ 0 ].text, ',' );

      if( isReminder( words[ 1 ].text ) && comma != NULL )
         *comma = 0;
      if( isReminder( words[ 1 ].text ) && isOf( &words[ 0 ], pleaseWords ) )
         removeWords( words, &in->count, 0, 1 );
   }
   if( in->count < 1 || words[ 0 ].quoted || !isReminder( words[ 0 ].text ) )
      return SAYINGS;
   english = ( words[ 0 ].text[ 0 ] | 32 ) == 'r';
   removeWords( words, &in->count, 0, 1 );

   /* The commas before the word that joins both parts are not needed. */
   for( int i = 0; i < in->count && from < 0; ++i )
      if( isOf( &words[ i ], thatWords ) || isOf( &words[ i ], linkWords ) )
         from = i;
   for( int i = 0; i < in->count && ( i < from || i == 0 ); ++i )
   {
      if( !words[ i ].quoted )
         words[ i ].text[ strcspn( words[ i ].text, "," ) ] = 0;
      if( *words[ i ].text != 0 )
         continue;
      removeWords( words, &in->count, i--, 1 );
      --from;
   }
   if( in->count > 0 && isOf( &words[ 0 ], whomWords ) )
   {
      removeWords( words, &in->count, 0, 1 );
      --from;
   }
   if( from >= 0 && isOf( &words[ from ], thatWords ) )
   {
      removeWords( words, &in->count, from, 1 );
      return IIF( in->count > 0, SAYINGS, SAY_REMIND_WHAT );
   }
   if( from >= 0 )
      removeWords( words, &in->count, from, 1 );

   /* What has to be done is said by a verb: zadzwonić, zadzwoniła, to call. */
   for( int i = IIF( from >= 0, from, 0 ); i < in->count; ++i )
   {
      if( words[ i ].quoted )
         continue;
      if( from >= 0 && put < EXAMPLES && isPast( words[ i ].text ) &&
          makeInfinitive( words[ i ].text, verbs[ put ], sizeof( verbs[ put ] ) ) )
         words[ i ].text = verbs[ put++ ];
      if( at < 0 && IIF( english, i + 1 < in->count && adg_compare_text( words[ i ].text, toDo ) == 0,
                         isInfinitive( words[ i ].text ) ) )
         at = IIF( i > 0 && isOf( &words[ i - 1 ], notWords ), i - 1, i );
   }
   if( at >= 0 )
      return IIF( insertWord( in, at, IIF( english, need, must ) ) && ( !english || insertWord( in, at, mine ) ),
                  SAYINGS, SAY_COMPLEX );

   /* What to remember is said by a name. "O 12" is an hour. */
   for( int i = 0; i + 1 < in->count && at < 0; ++i )
      if( isOf( &words[ i ], aboutWords ) && !isDigit( *words[ i + 1 ].text ) )
         at = i;
   if( at < 0 )
      return SAY_REMIND_WHAT;
   if( !insertWord( in, at, IIF( english, remember, keepIt ) ) || ( english && !insertWord( in, at, toDo ) ) ||
       !insertWord( in, at, IIF( english, need, must ) ) || ( english && !insertWord( in, at, mine ) ) )
      return SAY_COMPLEX;

   return SAYINGS;
}

/* "Od 9 do 20" says when the program can talk, so it has to be silent "przed 9 i po 20". The days of the week stay. */
static Saying turnHours( Reading *in, const Manner *scope, xBool english )
{
   static const char *clockWords[]  = { "przed", "po", "od", "do", "między", "a", "i", "oraz", "before", "after",
                                        "from", "since", "until", "between", "and", NULL };
   static char        before[][ 8 ] = { "przed", "before" };
   static char        also[][ 8 ]   = { "i", "and" };
   static char        behind[][ 8 ] = { "po", "after" };
   static char        times[ 2 ][ 16 ];
   const int          given[ 2 ]    = { scope->begins, scope->ends };
   int                ignored;

   for( int i = 0; i < in->count; )
      if( isOf( &in->words[ i ], clockWords ) || readClock( &in->words[ i ], &ignored ) )
         removeWords( in->words, &in->count, i, 1 );
      else
         ++i;
   for( int i = 0; i < 2; ++i )
      if( given[ i ] % 60 == 0 )
         snprintf( times[ i ], sizeof( times[ i ] ), "%d", given[ i ] / 60 );
      else
         snprintf( times[ i ], sizeof( times[ i ] ), "%d:%02d", given[ i ] / 60, given[ i ] % 60 );
   if( scope->begins > 0 &&
       ( !insertWord( in, in->count, before[ english ] ) || !insertWord( in, in->count, times[ 0 ] ) ) )
      return SAY_COMPLEX;
   if( scope->begins > 0 && scope->ends < FULL_DAY && !insertWord( in, in->count, also[ english ] ) )
      return SAY_COMPLEX;
   if( scope->ends < FULL_DAY &&
       ( !insertWord( in, in->count, behind[ english ] ) || !insertWord( in, in->count, times[ 1 ] ) ) )
      return SAY_COMPLEX;

   return SAYINGS;
}

/* What the program is told to do is turned into a wish of the user: "odpowiadaj krótko rano" into "chcę krótkich
 * odpowiedzi rano", "nie pytaj mnie o pracę" into "nie chcę pytań o pracę", and "nie odzywaj się przed 10" into "chcę
 * ciszy przed 10". It is noted in turned, because nothing else than such a wish can come of it, see readManner. So it
 * is with any other order of this kind, such as "odpowiadaj po angielsku", which cannot be followed.
 */
static Saying turnManners( Reading *in )
{
   static const char *shortAsks[]   = { "odpowiadaj krótko", "odpowiadaj krócej", "odpowiadaj zwięźle",
                                        "odpowiadaj mi krótko", "odpowiadaj mi krócej", "mów krótko", "mów krócej",
                                        "mów zwięźle", "pisz krótko", "pisz krócej", "pisz zwięźle", "answer briefly",
                                        "answer shortly", "answer in short", "be brief", "keep it short",
                                        "keep your answers short", NULL };
   static const char *fullAsks[]    = { "odpowiadaj pełnie", "odpowiadaj dokładnie", "odpowiadaj dokładniej",
                                        "odpowiadaj szczegółowo", "odpowiadaj dłużej", "odpowiadaj normalnie",
                                        "mów dokładniej", "mów dłużej", "pisz dokładniej", "pisz dłużej",
                                        "answer in full", "answer fully", "answer in detail", NULL };
   static const char *stopAsks[]    = { "nie pytaj mnie", "nie pytaj", "nie zadawaj mi pytań", "nie zadawaj pytań",
                                        "nie zadawaj mi żadnych pytań", "nie zadawaj żadnych pytań",
                                        "przestań mnie pytać", "przestań zadawać mi pytania",
                                        "przestań zadawać pytania", "don't ask me", "don't ask",
                                        "don't ask me questions", "don't ask me any questions",
                                        "stop asking me questions", "stop asking me", NULL };
   static const char *askAsks[]     = { "pytaj mnie", "pytaj", "możesz mnie pytać", "możesz pytać",
                                        "zadawaj mi pytania", "zadawaj pytania", "możesz mi zadawać pytania",
                                        "you can ask me questions", "you can ask me", "ask me questions", NULL };
   static const char *forgetAsks[]  = { "nie przypominaj mi", "nie przypominaj", "przestań mi przypominać",
                                        "przestań przypominać", "don't remind me", "stop reminding me", NULL };
   static const char *noteAsks[]    = { "przypominaj mi", "przypominaj", "możesz mi przypominać",
                                        "możesz przypominać", "you can remind me", NULL };
   static const char *hushAsks[]    = { "nie odzywaj się", "nie odzywaj się do mnie", "nie przeszkadzaj mi",
                                        "nie przeszkadzaj", "nie zaczepiaj mnie", "nie zaczynaj rozmowy",
                                        "nie pisz do mnie", "don't disturb me", "don't disturb", "don't write to me",
                                        "don't talk to me", "be quiet", NULL };
   static const char *talkAsks[]    = { "odzywaj się", "odzywaj się do mnie", "możesz się odzywać",
                                        "możesz się do mnie odzywać", "możesz mi przeszkadzać",
                                        "możesz zaczynać rozmowę", "zaczynaj rozmowę", "pisz do mnie",
                                        "możesz do mnie pisać", "you can write to me", "write to me",
                                        "you can talk to me", "talk to me", NULL };
   static const struct
   {
      const char **asks;
      MannerKind   kind;
      xBool        wanted;
   } turns[]                        = { { shortAsks, MANNER_SHORT, T },      { fullAsks, MANNER_SHORT, F },
                                        { stopAsks, MANNER_QUESTIONS, F },   { askAsks, MANNER_QUESTIONS, T },
                                        { forgetAsks, MANNER_REMINDERS, F }, { noteAsks, MANNER_REMINDERS, T },
                                        { hushAsks, MANNER_SILENCE, T },     { talkAsks, MANNER_SILENCE, F } };
   static const char *beginnings[]  = { "answer", "be", "keep", "don't", "stop", "you", "ask", "write", "talk", NULL };
   static const char *orderWords[]  = { "odpowiadaj", "mów", "pisz", "pytaj", "przypominaj", "odzywaj", "answer",
                                        "speak", NULL };
   static const char *emptyWords[]  = { "mi", "mnie", "już", "więcej", "nigdy", "nic", "niczym", "tylko", "dopiero",
                                        "anything", "anymore", "now", "only", NULL };
   static const char *nothings[]    = { "nic", "niczym", "anything", NULL };
   static const char *aboutWords[]  = { "o", "about", "of", NULL };
   static char        words[][ 16 ] = { "odpowiedzi", "pytań", "przypomnień", "ciszy" };
   static char        names[][ 16 ] = { "answers", "questions", "reminders", "silence" };
   static char        brief[]       = "krótkich";
   static char        small[]       = "short";
   static char        wish[]        = "chcę";
   static char        want[]        = "want";
   static char        deny[]        = "nie";
   static char        without[]     = "not";
   static char        never[]       = "don't";
   static char        mine[]        = "I";
   static char        weekend[][ 9 ] = { "weekendy", "weekends" };
   static char        before[][ 9 ] = { "przed", "before" };
   static char        behind[][ 9 ] = { "po", "after" };
   Word              *all           = in->words;
   Saying             problem       = SAYINGS;
   Manner             scope         = { .kind = MANNER_SILENCE };
   char               bare[ WORDS ][ 64 ];
   Word               plain[ WORDS ];
   int                places[ WORDS ];
   int                count         = 0;
   int                turn          = -1;
   int                size          = 0;
   int                at            = 0;
   int                ignored;
   xBool              english;
   xBool              wanted;

   if( in->to->form != FORM_STATEMENT )
      return SAYINGS;

   /* The commas and "proszę" can be anywhere, and "do not" is the same as "don't". */
   for( int i = 0; i < in->count; ++i )
   {
      places[ count ] = i;
      plain[ count ]  = bareOf( &all[ i ], bare[ count ] );
      if( count > 0 && !all[ i ].quoted && adg_compare_text( plain[ count ].text, without ) == 0 &&
          adg_compare_text( plain[ count - 1 ].text, "do" ) == 0 )
         plain[ count - 1 ].text = never;
      else
         count += !isOf( &plain[ count ], pleaseWords );
   }
   for( int i = 0; i < count && turn < 0; ++i )
      for( size_t j = 0; j < sizeof( turns ) / sizeof( *turns ); ++j )
      {
         const int found = startsWith( plain + i, count - i, turns[ j ].asks );

         if( found <= size )
            continue;
         size = found;
         turn = ( int )j;
         at   = i;
      }
   in->turned = turn >= 0 ||
                ( count > 0 && isOf( &plain[ count > 1 && isOf( &plain[ 0 ], notWords ) ], orderWords ) );
   if( turn < 0 )
      return IIF( in->turned, SAY_NO_MANNER, SAYINGS );
   english = isOf( &plain[ at ], beginnings );
   wanted  = turns[ turn ].wanted;
   removeWords( all, &in->count, places[ at ], places[ at + size - 1 ] - places[ at ] + 1 );

   /* The rest can only say when, or about what. */
   for( int i = 0; i < in->count; )
   {
      if( !all[ i ].quoted )
         all[ i ].text[ strcspn( all[ i ].text, "," ) ] = 0;
      if( i + 1 < in->count && isOf( &all[ i ], aboutWords ) && isOf( &all[ i + 1 ], nothings ) )
         removeWords( all, &in->count, i, 2 );
      else if( *all[ i ].text == 0 || isOf( &all[ i ], emptyWords ) || isOf( &all[ i ], pleaseWords ) )
         removeWords( all, &in->count, i, 1 );
      else
         ++i;
   }
   if( in->count > 0 )
      makeSmall( all[ 0 ].text );
   for( int i = 0; i + 1 < in->count; ++i )
   {
      if( isOf( &all[ i ], inWords ) && isOf( &all[ i + 1 ], endWords ) )
         all[ i + 1 ].text = weekend[ english ];
      if( !readClock( &all[ i + 1 ], &ignored ) )
         continue;
      if( isOf( &all[ i ], untilWords ) && !( i > 1 && isOf( &all[ i - 2 ], sinceWords ) ) )
         all[ i ].text = before[ english ];
      else if( isOf( &all[ i ], sinceWords ) && !( i + 2 < in->count && isOf( &all[ i + 2 ], untilWords ) ) )
         all[ i ].text = behind[ english ];
   }

   /* What it is about is a name, also when it looks like a verb: about work. */
   for( int i = 0; i + 1 < in->count; ++i )
      if( isOf( &all[ i ], aboutWords ) )
      {
         const int name = i + 1 + ( i + 2 < in->count && isOf( &all[ i + 1 ], ownWords ) );

         all[ name ].quoted = T;
         break;
      }
   if( turns[ turn ].kind == MANNER_SILENCE && !wanted && readScope( all, in->count, 0, &scope ) && scope.exact &&
       scope.begins < scope.ends )
   {
      problem = turnHours( in, &scope, english );
      wanted  = T;
   }

   if( problem != SAYINGS || !insertWord( in, 0, IIF( english, names, words )[ turns[ turn ].kind ] ) ||
       ( turns[ turn ].kind == MANNER_SHORT && !insertWord( in, 0, IIF( english, small, brief ) ) ) ||
       !insertWord( in, 0, IIF( english, want, wish ) ) ||
       ( !wanted && !insertWord( in, 0, IIF( english, without, deny ) ) ) || ( english && !insertWord( in, 0, mine ) ) )
      return SAY_COMPLEX;

   return SAYINGS;
}

/* "Adagio, co mam dziś?" */
static void dropName( Reading *in )
{
   char bare[ 64 ];

   if( in->count > 1 && endsWith( in->words[ 0 ].text, "," ) &&
       adg_compare_text( bareOf( &in->words[ 0 ], bare ).text, "Adagio" ) == 0 )
      removeWords( in->words, &in->count, 0, 1 );
}

/* The words are turned into the parts of a sentence. SAYINGS is returned when it is
 * understood, and otherwise the reason why not.
 */
static Saying takeParts( Reading *in )
{
   static const char *englishAsks[] = { "what", "where", "when", "how", "on", "since", "until", "with", NULL };
   static const char *helpWords[]   = { "do", "does", "did", NULL };
   Sentence          *to            = in->to;
   Word              *words         = in->words;
   xBool              quoted        = F;
   xBool              who           = F;
   xBool              what          = F;
   xBool              helped;
   xBool              denied;
   Saying             problem;
   int                side          = 0;
   int                at;

   dropName( in );
   problem = turnManners( in );
   if( problem == SAYINGS && !in->turned )
      problem = turnReminder( in );
   if( problem == SAYINGS )
      problem = takeSource( in );
   if( problem != SAYINGS )
      return problem;
   takeRepeats( in );
   if( in->count < 1 )
      return SAY_NOT_UNDERSTOOD;
   cutCommas( words, in->count );
   joinItems( in );
   for( int i = 0; i < in->count; ++i )
   {
      quoted = quoted || words[ i ].quoted;
      if( !words[ i ].quoted && ( hasComma( words[ i ].text ) || endsWith( words[ i ].text, ":" ) ) )
         return SAY_COMPLEX;
   }

   /* The words at the beginning of a question. */
   if( takeWhole( in, &problem ) )
      return problem;
   turnDuties( in );
   if( ( at = startsWith( words, in->count, oftenAsks ) ) > 0 )
   {
      to->form  = FORM_HABITS;
      in->usual = T;
   }
   else if( ( at = startsWith( words, in->count, whenAsks ) ) > 0 )
      to->form = IIF( in->usual, FORM_HABITS, FORM_WHEN );
   else if( ( at = startsWith( words, in->count, withAsks ) ) > 0 )
      to->form = FORM_WITH;
   else if( ( isOf( &words[ 0 ], otherWords ) && !asksHow( words, in->count ) ) ||
            ( in->count > 1 && isOf( &words[ 0 ], nounWords ) && isOf( &words[ 1 ], whatWords ) ) )
      return SAY_NOT_UNDERSTOOD;
   else
   {
      who  = isOf( &words[ 0 ], whoWords );
      what = isOf( &words[ 0 ], whatWords ) || asksHow( words, in->count );
      at   = IIF( who || what || isOf( &words[ 0 ], ifWords ), 1, 0 );
   }
   if( at > 0 )
   {
      to->form = IIF( to->form == FORM_STATEMENT, FORM_QUESTION, to->form );
      if( !isOf( &words[ 0 ], ifWords ) )
      {
         to->asks = takeText( in, 0, at );
         makeSmall( to->asks );
      }
      helped = isOf( &words[ 0 ], englishAsks );
      removeWords( words, &in->count, 0, at );

      /* When do I play tennis? "Do" is a Polish word too. */
      if( helped && in->count > 1 && isOf( &words[ 0 ], helpWords ) )
         removeWords( words, &in->count, 0, 1 );

      /* Co to jest Adagio? Kto to jest Jan? */
      if( ( what || who ) && in->count > 2 && isOf( &words[ 0 ], isWords ) && isOf( &words[ 1 ], beWords ) )
         removeWords( words, &in->count, 0, 1 );
   }

   if( quoted && !who && !what && !in->apart && ( to->form == FORM_STATEMENT || to->form == FORM_QUESTION ) &&
       takeStrict( in ) )
      return SAYINGS;

   /* Two forms of one word: kawy = kawę. */
   for( int i = 1; i + 1 < in->count; ++i )
      if( !words[ i ].quoted && strcmp( words[ i ].text, ADG_SAME ) == 0 )
      {
         const int end = i - IIF( i > 1 && isOf( &words[ i - 1 ], notWords ), 1, 0 );

         to->positive = end == i;
         to->subject  = takeText( in, 0, end );
         to->relation = takeText( in, i, i + 1 );
         to->object   = takeText( in, i + 1, in->count );
         to->whole    = T;
         return SAYINGS;
      }

   side    = sideOf( in );
   problem = takeTimes( words, &in->count, side, to );
   if( problem == SAYINGS )
      problem = takeMarks( in, side );
   if( problem != SAYINGS )
      return problem;
   if( what && takeList( in ) )
      return SAYINGS;
   if( in->count < 1 )
      return SAY_NOT_UNDERSTOOD;

   denied = in->count > 2 && isOf( &words[ 0 ], notWords ) && isOf( &words[ 1 ], wholeWords );
   if( denied )
      removeWords( words, &in->count, 0, 1 );

   /* The verb divides the sentence. */
   problem = takeVerb( in, &at );
   if( problem != SAYINGS )
      return problem;
   if( who )
      return takeWho( in, at );
   if( what )
      return takeWhat( in, at );
   moveHours( in, &at );
   problem = takeKind( in, &at, denied );
   if( problem == SAYINGS )
      problem = takeStatement( in, at );
   if( problem == SAYINGS )
      takeNone( in );

   return problem;
}

/* The days about which it is asked are put in the question. In "co zwykle robię w piątek?" every Friday is meant. */
static void takeDays( Reading *in )
{
   Sentence *to = in->to;
   int64_t   first;
   int64_t   last;

   to->days  = IIF( in->apart, in->days, 0 );
   in->apart = F;
   if( to->days != 0 || *to->from == 0 || strcmp( to->from, to->until ) != 0 ||
       !adg_days( to->from, &first, &last ) || first != last )
      return;
   to->days   = 1 << weekdayOf( first );
   *to->from  = 0;
   *to->until = 0;
}

/* The verb divides a sentence: the one before it is the subject, and everything after it
 * is the object. The verb is given when the user has pointed at it. A question with a time
 * is about the state at that time. Nothing is guessed: when a sentence is not clear, the
 * reason is returned. SAYINGS is returned when it is understood. With strict every word is
 * one part.
 */
static Saying understand( const AdgMemory *memory, const char *text, const char *verb, xBool strict, Sentence *to )
{
   const size_t size    = strlen( text ) + 1;
   char        *copy    = memcpy( grow( NULL, size ), text, size );
   Saying       problem = SAY_NOT_UNDERSTOOD;
   Word         words[ WORDS ];
   Manner       manner;
   Reading      in      = { .memory = memory, .words = words, .verb = verb, .to = to };

   *to      = ( Sentence )NO_SENTENCE;
   to->text = grow( NULL, 3 * size + 2 * REPEAT_BYTES );
   to->form = IIF( cutEnd( copy ), FORM_QUESTION, FORM_STATEMENT );
   in.room  = to->text;
   in.count = cutWords( copy, words );

   if( in.count < 0 )
      problem = SAY_COMPLEX;
   else if( strict && takeStrict( &in ) )
      problem = SAYINGS;
   else if( in.count > 0 )
      problem = takeParts( &in );
   if( problem == SAYINGS && to->form == FORM_HABITS )
      takeDays( &in );
   if( in.turned && ( problem != SAYINGS || to->form != FORM_STATEMENT || to->subject == NULL ||
                      !readManner( to->relation, to->object, &manner ) ) )
      problem = SAY_NO_MANNER;
   else if( in.turned && manner.kind == MANNER_REMINDERS && *manner.topic != 0 && to->positive &&
            !isAvoided( MANNER_REMINDERS, to->object ) )
      problem = SAY_REMIND_DAY;

   /* Nothing that was said is left out. */
   if( problem == SAYINGS && in.apart )
      problem = SAY_COMPLEX;

   free( copy );
   if( problem != SAYINGS )
      sentenceFree( to );

   return problem;
}

/* "Kawę i herbatę" are two things, but "chleb z masłem i dżemem" stays one. "Kupić chleb i masło" are two
 * matters with the same first word, and "kupić chleb i zadzwonić do mamy" are two matters as well. The things
 * are written in the text copy, which has to be freed, and their number is returned.
 */
static int cutObjects( const Sentence *sentence, char *parts[ WORDS ], char **copy )
{
   const size_t size  = strlen( sentence->object ) + 1;
   char        *text  = memcpy( grow( NULL, size ), sentence->object, size );
   char        *room  = grow( NULL, ( WORDS + 1 ) * size );
   Word         words[ WORDS ];
   int          verbs[ WORDS ]; /* the first word that belongs to the part, or -1 */
   int          from[ WORDS ];
   int          until[ WORDS ];
   const int    count = IIF( sentence->whole, 0, cutWords( text, words ) );
   const xBool  duty  = count > 2 && !words[ 0 ].quoted && isInfinitive( words[ 0 ].text );
   int          put   = 0;

   *copy      = room;
   parts[ 0 ] = sentence->object;
   for( int i = 0, start = 0; i <= count; ++i )
   {
      const int   last = put - 1;
      const xBool verb = duty && start < i && isInfinitive( words[ start ].text );
      const xBool next = put == 0 || !duty || until[ last ] - from[ last ] == 1 + ( verbs[ last ] == from[ last ] );

      if( i < count && !isOf( &words[ i ], andWords ) )
         continue;
      if( verb || ( i == start + 1 && next ) )
      {
         verbs[ put ] = IIF( verb, start, IIF( duty, verbs[ last ], -1 ) );
         from[ put ]  = start;
         until[ put ] = i;
         ++put;
      }
      else if( duty )
         until[ last ] = i;
      else
      {
         put = 0;
         break;
      }
      start = i + 1;
   }
   for( int i = 0; i < put && put > 1; ++i )
   {
      parts[ i ] = room;
      if( verbs[ i ] >= 0 && verbs[ i ] != from[ i ] )
      {
         joinWords( &room, words, verbs[ i ], verbs[ i ] + 1 );
         room[ -1 ] = ' ';
      }
      joinWords( &room, words, from[ i ], until[ i ] );
   }
   free( text );

   return IIF( put > 1, put, 1 );
}

/* T is returned when the whole text, without the marks at its end, is on the list. */
static xBool isOneOf( const char *text, const char *words[] )
{
   size_t size = strlen( text ) + 1;
   char  *copy = memcpy( grow( NULL, size ), text, size );
   xBool  found;

   cutEnd( copy );
   found = among( copy, words );
   free( copy );

   return found;
}

/* A word can be repeated from the question in another form: "Nie lubi kawy". The verb has to be
 * the same, because "nie lubię" says about somebody else than "lubi".
 */
static xBool isRepeated( const AdgMemory *memory, const char *word, const Sentence *about )
{
   const char *parts[] = { about->relation, about->subject, about->object };
   char        part[ 256 ];

   for( int i = 0; i < 3; ++i )
      for( const char *at = parts[ i ]; *at != 0; at += strspn( at, " " ) )
      {
         const size_t size = strcspn( at, " " );

         cutText( part, sizeof( part ), at, size );
         if( adg_same( memory, word, part ) || ( i > 0 && adg_alike( word, part ) ) )
            return T;
         at += size;
      }

   return F;
}

/* A longer answer repeats words of the question: "Tak, lubi", "Nie lubi kawy". When it can be
 * understood in two ways, as "Tak, nie lubi" can, it is not taken for an answer.
 */
static Reply longReply( const AdgMemory *memory, const char *message, const Sentence *about )
{
   char       *copy  = memcpy( grow( NULL, strlen( message ) + 1 ), message, strlen( message ) + 1 );
   const xBool apart = copy[ strcspn( copy, " ,." ) ] == ',';
   Word        words[ WORDS ];
   xBool       denied = F;
   Reply       reply  = REPLY_NONE;
   int         count;

   for( char *c = strpbrk( copy, ",.;!" ); c != NULL; c = strpbrk( c, ",.;!" ) )
      *c = ' ';
   count = cutWords( copy, words );
   if( count > 1 && isOf( &words[ 0 ], yesWords ) )
      reply = REPLY_YES;
   else if( count > 1 && ( isOf( &words[ 0 ], noWords ) || ( language == 0 && isOf( &words[ 0 ], englishNoWords ) ) ) )
      reply = REPLY_NO;

   for( int i = 1; i < count && reply != REPLY_NONE; ++i )
   {
      denied = denied || isOf( &words[ i ], notWords );
      if( !isOf( &words[ i ], notWords ) && !isRepeated( memory, words[ i ].text, about ) )
         reply = REPLY_NONE;
   }
   if( denied != ( reply == REPLY_NO && apart ) )
      reply = REPLY_NONE;
   free( copy );

   return reply;
}

/* What is said to a question, or to the last answer when about is NULL. */
static Reply replyOf( const AdgMemory *memory, const char *message, const Sentence *about )
{
   if( strchr( message, '?' ) != NULL )
      return REPLY_NONE;
   if( isOneOf( message, yesWords ) )
      return REPLY_YES;
   if( isOneOf( message, noWords ) || ( language == 0 && isOneOf( message, englishNoWords ) ) )
      return REPLY_NO;
   if( isOneOf( message, unsureWords ) )
      return REPLY_UNSURE;
   if( isOneOf( message, laterWords ) )
      return REPLY_LATER;
   if( isOneOf( message, neverWords ) )
      return REPLY_NEVER;
   if( isOneOf( message, yetWords ) )
      return IIF( about != NULL && about->done, REPLY_NO, REPLY_LATER );

   return IIF( about != NULL && strcmp( about->relation, ADG_SAME ) != 0, longReply( memory, message, about ),
               REPLY_NONE );
}

/* In "Nie, Ala mieszka w Gdańsku" a sentence follows the answer. The sentence is returned and the
 * answer is put in reply. The whole message is returned when it does not begin with an answer.
 */
static const char *afterReply( const char *message, Reply *reply )
{
   const size_t size = strcspn( message, "," );
   char         first[ 32 ];

   *reply = REPLY_NONE;
   if( message[ size ] == 0 || size >= sizeof( first ) )
      return message;
   cutText( first, sizeof( first ), message, size );
   *reply = replyOf( NULL, first, NULL );
   if( *reply != REPLY_YES && *reply != REPLY_NO )
      return message;

   return message + size + 1 + strspn( message + size + 1, " \t\r\n" );
}

/* When the whole text is one word of the sentence, perhaps with "się", it is put in verb. */
static xBool pointsAt( const char *text, const char *sentence, char *verb, size_t size )
{
   char *answer = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   char *copy   = memcpy( grow( NULL, strlen( sentence ) + 1 ), sentence, strlen( sentence ) + 1 );
   Word  one[ WORDS ];
   Word  words[ WORDS ];
   int   count;
   xBool found = F;

   cutEnd( answer );
   cutEnd( copy );
   count = cutWords( answer, one );
   if( count == 1 || ( count == 2 && isOf( &one[ 1 ], selfWords ) ) )
   {
      count = cutWords( copy, words );
      for( int i = 0; i < count; ++i )
         found = found || adg_compare_text( words[ i ].text, one[ 0 ].text ) == 0;
      snprintf( verb, size, "%s", one[ 0 ].text );
   }
   free( copy );
   free( answer );

   return found;
}

/* The words, the person and the time of a sentence, as they are needed by the library. */
static AdgExperience keyOf( const Sentence *one )
{
   AdgExperience key = { 0 };

   key.positive = one->positive;
   key.subject  = one->subject;
   key.relation = one->relation;
   key.object   = one->object;
   key.from     = ( char * )one->from;
   key.until    = ( char * )one->until;
   key.with     = ( char * )one->with;

   return key;
}

static xBool isDated( const AdgExperience *item )
{
   return *item->from != 0 || *item->until != 0;
}

/* A part is written in quotes when it would be understood in another way without
 * them.
 */
static void putPart( Text *to, const char *part )
{
   const Word word   = { ( char * )part, F };
   xBool      quoted = *part == 0 || strpbrk( part, " \t\r\n" ) != NULL || *part == '"' ||
                  strchr( ".!?", part[ strlen( part ) - 1 ] ) != NULL || among( part, notWords ) ||
                  isTimeWord( &word ) || among( part, sinceWords ) || among( part, untilWords ) ||
                  among( part, withWords );

   if( quoted )
      putText( to, "\"" );
   putText( to, part );
   if( quoted )
      putText( to, "\"" );
}

/* A record in the form in which it can be corrected: every part is one word or is in quotes, and then come
 * the person and the time, see takeTail.
 */
static void putRecord( Text *to, const AdgExperience *item )
{
   char       with[ 8 ];
   const char *name  = strchr( item->with, ' ' );
   const xBool whole = beginsWith( item->subject, wholeWords ); /* nie "każdy pies" lubi spacery */

   if( !item->positive && whole )
   {
      putText( to, say( SAY_NOT ) );
      putText( to, " " );
   }
   putPart( to, item->subject );
   putText( to, " " );
   if( !item->positive && !whole )
   {
      putText( to, say( SAY_NOT ) );
      putText( to, " " );
   }
   putPart( to, item->relation );
   if( *item->object != 0 )
   {
      putText( to, " " );
      putPart( to, item->object );
   }
   if( *item->with != 0 )
   {
      cutText( with, sizeof( with ), item->with, strcspn( item->with, " " ) );
      if( name == NULL || !among( with, withWords ) )
      {
         strcpy( with, withWords[ 0 ] );
         name = item->with;
      }
      putText( to, " " );
      putText( to, with );
      putText( to, " " );
      putPart( to, name + strspn( name, " " ) );
   }
   if( adg_is_event( item ) )
   {
      putText( to, " " );
      putText( to, item->from );
      return;
   }
   if( *item->from != 0 )
   {
      putText( to, " " );
      putText( to, say( SAY_SINCE ) );
      putText( to, item->from );
   }
   if( *item->until != 0 )
   {
      putText( to, " " );
      putText( to, say( SAY_UNTIL ) );
      putText( to, item->until );
   }
}

/* A time is written in words: w piątek, 8 stycznia 2027; w maju 2027; w 2027 roku. After "od" and "do" only
 * its name is needed: 8 stycznia 2027; maja 2027; 2027 roku.
 */
static void putDate( Text *to, const char *when, xBool after )
{
   static const char *days[ 7 ][ LANGUAGES ]    = { { "on Monday", "w poniedziałek" }, { "on Tuesday", "we wtorek" },
                                                    { "on Wednesday", "w środę" },     { "on Thursday", "w czwartek" },
                                                    { "on Friday", "w piątek" },       { "on Saturday", "w sobotę" },
                                                    { "on Sunday", "w niedzielę" } };
   static const char *names[ 12 ][ LANGUAGES ]  = { { "January", "stycznia" },  { "February", "lutego" },
                                                    { "March", "marca" },       { "April", "kwietnia" },
                                                    { "May", "maja" },          { "June", "czerwca" },
                                                    { "July", "lipca" },        { "August", "sierpnia" },
                                                    { "September", "września" }, { "October", "października" },
                                                    { "November", "listopada" }, { "December", "grudnia" } };
   static const char *within[ 12 ][ LANGUAGES ] = { { "in January", "w styczniu" },
                                                    { "in February", "w lutym" },
                                                    { "in March", "w marcu" },
                                                    { "in April", "w kwietniu" },
                                                    { "in May", "w maju" },
                                                    { "in June", "w czerwcu" },
                                                    { "in July", "w lipcu" },
                                                    { "in August", "w sierpniu" },
                                                    { "in September", "we wrześniu" },
                                                    { "in October", "w październiku" },
                                                    { "in November", "w listopadzie" },
                                                    { "in December", "w grudniu" } };
   char               day[ ADG_DAY_BYTES ];
   int64_t            first;
   int64_t            last;
   int                month;

   if( !adg_days( when, &first, &last ) )
      return;
   adg_day_text( first, day );
   month = atoi( day + 5 ) - 1;

   if( strlen( when ) == 4 )
      putFormat( to, say( IIF( after, SAY_YEAR, SAY_IN_YEAR ) ), when );
   else if( strlen( when ) == 7 )
      putFormat( to, "%s %.4s", IIF( after, names[ month ][ language ], within[ month ][ language ] ), day );
   else
   {
      if( strchr( when, 'W' ) != NULL )
         putText( to, say( IIF( after, SAY_WEEK, SAY_IN_WEEK ) ) );
      else if( !after )
      {
         putText( to, days[ ( ( first + 3 ) % 7 + 7 ) % 7 ][ language ] );
         putText( to, ", " );
      }
      putFormat( to, "%d %s %.4s", atoi( day + 8 ), names[ month ][ language ], day );
   }
}

/* How far the day is from today: (jutro), (3 dni temu). A day farther than a week needs no such word. */
static void putNear( Text *to, int64_t days )
{
   static const Saying names[] = { SAY_TWO_DAYS_AGO, SAY_YESTERDAY, SAY_TODAY, SAY_TOMORROW, SAY_IN_TWO_DAYS };

   if( days < -7 || days > 7 )
      return;
   putText( to, " (" );
   if( days >= -2 && days <= 2 )
      putText( to, say( names[ days + 2 ] ) );
   else
      putFormat( to, say( IIF( days > 0, SAY_IN_DAYS, SAY_DAYS_AGO ) ), ( int )IIF( days > 0, days, -days ) );
   putText( to, ")" );
}

/* When it was: w piątek, 8 stycznia 2027 (jutro); od 2020 roku do 2024 roku. */
static void putWhen( Text *to, const char *from, const char *until, xBool nearby )
{
   int64_t first;
   int64_t last;

   if( *from != 0 && strcmp( from, until ) == 0 )
   {
      putDate( to, from, F );
      if( nearby && adg_days( from, &first, &last ) && first == last )
         putNear( to, first - todayOf() );
      return;
   }
   if( *from != 0 )
   {
      putText( to, say( SAY_SINCE ) );
      putDate( to, from, T );
   }
   if( *from != 0 && *until != 0 )
      putText( to, " " );
   if( *until != 0 )
   {
      /* In the year 2027 "do 2027 roku" would sound like the past. */
      const xBool during = adg_days( until, &first, &last ) && first < last && first <= todayOf() && last >= todayOf();

      putText( to, say( IIF( during, SAY_UNTIL_END, SAY_UNTIL ) ) );
      putDate( to, until, T );
   }
   if( nearby && ( *from == 0 || *until == 0 ) &&
       adg_days( IIF( *from != 0, from, until ), &first, &last ) && first == last )
      putNear( to, first - todayOf() );
}

/* The parts are divided by the text between. The missing ones can be NULL. With nearby it is told also how far
 * the day is from today.
 */
static void putParts( Text *to, const char *between, const AdgExperience *one, xBool positive, xBool nearby )
{
   const xBool after = among( one->relation, isWords ); /* hasło to nie banan */
   const xBool whole = !positive && one->subject != NULL && beginsWith( one->subject, wholeWords );

   /* Nie każdy pies lubi spacery. */
   if( whole )
   {
      putText( to, say( SAY_NOT ) );
      putText( to, " " );
   }
   putText( to, IIF( one->subject != NULL, one->subject, say( SAY_WHO ) ) );
   if( whole )
      makeSmall( to->data + to->length - strlen( one->subject ) );
   putText( to, between );
   positive = positive || whole;
   if( !positive && !after )
   {
      putText( to, say( SAY_NOT ) );
      putText( to, " " );
   }
   putText( to, one->relation );
   if( !positive && after )
   {
      putText( to, " " );
      putText( to, say( SAY_NOT ) );
   }
   if( one->object == NULL || *one->object != 0 )
   {
      putText( to, between );
      putText( to, IIF( one->object != NULL, one->object, say( SAY_WHAT ) ) );
   }
   if( *one->with != 0 )
   {
      putText( to, between );
      putText( to, one->with );
   }
   if( isDated( one ) )
   {
      putText( to, between );
      putWhen( to, one->from, one->until, nearby );
   }
}

static void putSentence( Text *to, const AdgExperience *one, xBool positive, xBool nearby )
{
   putParts( to, " ", one, positive, nearby );
}

/* ---------------------------------------------------------------------------------------------
   The answers from the memory
   --------------------------------------------------------------------------------------------- */

/* What is told about the past cannot change any more, and a matter is open until it is done. Some things the user does
 * not want to be asked about.
 */
static AdgNature natureOf( const AdgMemory *memory, const AdgExperience *item )
{
   if( isAvoided( MANNER_QUESTIONS, item->subject ) || isAvoided( MANNER_QUESTIONS, item->relation ) ||
       isAvoided( MANNER_QUESTIONS, item->object ) )
      return ADG_PRIVATE;

   return IIF( isPast( item->relation ), ADG_OVER, IIF( isDuty( memory, item ), ADG_TO_DO, ADG_LASTING ) );
}

/* The file is opened anew for every message, so the changes made by another
 * program are seen and are not overwritten. When NULL is returned, the reason is
 * put in error.
 */
static AdgMemory *openMemory( Text *error )
{
   size_t     badLine;
   AdgMemory *memory = adg_open( memoryFile, &badLine );

   if( memory == NULL && badLine == ADG_BAD_VERSION )
      putText( error, say( SAY_MEMORY_NEWER ) );
   else if( memory == NULL && badLine > 0 )
      putFormat( error, say( SAY_MEMORY_DAMAGED ), badLine );
   else if( memory == NULL )
      putText( error, say( SAY_MEMORY_OPEN ) );
   else
   {
      adg_set_nature( memory, natureOf );
      loadManners( memory );
      brief = isWanted( MANNER_SHORT, time( NULL ) );
   }

   return memory;
}

/* The number of uses. */
static void putUses( Text *to, uint64_t recalled )
{
   if( recalled > 0 )
      putFormat( to, say( SAY_RECALLED ), recalled );
}

/* "Nie" said to a question is saved in the words of the question, as "Jan | nie ma | dyżur". Nobody
 * says it in this way, so it is written as "to nieprawda, że Jan ma dyżur". A denial in the words of
 * the user stays as it is: Ala nie lubi kawy. So does one with a beginning: Ala nie mieszka w Krakowie
 * od 2025 roku.
 */
static xBool isReplied( const AdgMemory *memory, const AdgExperience *item )
{
   const AdgExperience *other   = NULL;
   xBool                same    = F;
   xBool                another = F;

   if( item->positive || item->kind != ADG_DECIDED || strcmp( item->relation, ADG_SAME ) == 0 ||
       ( isDated( item ) && !adg_is_event( item ) ) || beginsWith( item->subject, wholeWords ) )
      return F;

   while( ( other = adg_find( memory, other, item->subject, item->relation, item->object ) ) != NULL )
   {
      const xBool exact = adg_compare_text( other->object, item->object ) == 0;

      if( !adg_belongs( memory, other, item ) )
         continue;
      if( exact && !other->positive && other->kind != ADG_DECIDED )
         return F;
      same    = same || ( exact && other->positive );
      another = another || ( !exact && other->positive );
   }

   return same || !another;
}

/* What an experience says. Its time is left out when it was told just before. */
static void putStated( Text *to, const AdgMemory *memory, const AdgExperience *item, xBool timed, xBool nearby )
{
   const xBool   replied = isReplied( memory, item );
   AdgExperience said    = *item;
   size_t        start;

   if( !timed )
   {
      said.from  = "";
      said.until = "";
   }
   if( replied )
      putText( to, say( SAY_UNTRUE ) );
   start = to->length;
   putSentence( to, &said, item->positive || replied, nearby );
   if( replied && isWhole( item->subject ) ) /* to nieprawda, że żaden pies nie lubi kąpieli */
      makeSmall( to->data + start );
}

/* One experience, on its own line: from whom, what, and its uses in the answers given before. The day on
 * which it was saved is put only when it was asked about.
 */
static void putExperience( Text *to, const AdgMemory *memory, const AdgExperience *item, xBool saved, xBool timed )
{
   char day[ ADG_DAY_BYTES ];

   putText( to, "\n• " );
   putFormat( to, say( SAY_RECORD ), item->id );
   if( saved )
   {
      adg_day_text( item->said, day );
      putDate( to, day, T );
      putText( to, ", " );
   }
   putText( to, IIF( strcmp( item->source, ADG_USER ) == 0, say( SAY_FROM_USER ), item->source ) );
   if( item->kind == ADG_DECIDED )
      putText( to, say( SAY_DECIDED ) );
   else if( item->kind == ADG_ASSUMED )
      putText( to, say( SAY_ASSUMED ) );
   putText( to, ": " );
   putStated( to, memory, item, timed, F );
   putUses( to, item->recalled );
}

/* With what an answer begins. What is over is told with other words, unless it was asked about the past. In
 * "muszę oddać raport do piątku" nothing ends on Friday by itself.
 */
static Saying beginningOf( const AdgMemory *memory, const AdgFact *fact, const AdgExperience *item,
                           const Sentence *asked )
{
   const xBool past = isPast( IIF( asked->relation != NULL, asked->relation, item->relation ) );

   if( fact->answer == ADG_NO )
      return SAY_NO;
   if( fact->planned )
      return IIF( fact->due < todayOf(), SAY_PASSED, SAY_PLANNED );
   if( fact->ended && !past && !isDuty( memory, item ) )
      return SAY_ENDED;

   return IIF( adg_is_event( item ) && item->ends < todayOf() && !past && !isPast( item->relation ),
               SAY_OVER, SAY_YES );
}

/* T is returned when it is told with the answer how many experiences confirm it. */
static xBool isCounted( const AdgFact *fact )
{
   return fact->certainty > 0 && !brief;
}

/* The answer itself and the number of its confirmations, without the experiences it comes from. The
 * number says how many times it was heard. It is not given in percent, because that would look like
 * the chance of being right. The words are those of the item, which has to agree with the answer.
 */
static void putAnswer( Text *to, const AdgMemory *memory, const AdgFact *fact, const AdgExperience *item,
                       const Sentence *asked )
{
   const size_t against = IIF( fact->answer == ADG_YES, fact->othersNo, fact->othersYes );

   if( fact->answer == ADG_CONFLICT )
   {
      putText( to, say( SAY_CONFLICT ) );
      putSentence( to, item, T, T );
      putFormat( to, say( SAY_COUNTS ), fact->confirmed, fact->denied );
   }
   else
   {
      putText( to, say( beginningOf( memory, fact, item, asked ) ) );
      putStated( to, memory, item, T, T );
      putText( to, "." );
   }
   if( fact->assumed )
      putText( to, say( SAY_ASSUMPTION ) );
   else if( fact->reported )
      putText( to, say( SAY_ONLY_OTHERS ) );
   else if( fact->planned && fact->answer == ADG_YES && fact->due < todayOf() )
      putText( to, say( SAY_NOT_TOLD ) );
   else if( isCounted( fact ) )
      putFormat( to, say( SAY_CONFIRMED ), fact->confirmed + fact->denied,
                 IIF( fact->certainty == 100, say( SAY_DECIDED ), "" ) );
   if( !fact->reported && fact->answer != ADG_CONFLICT && against > 0 )
      putFormat( to, say( SAY_OTHERS ), against );
}

static WebMark markOf( const AdgFact *fact )
{
   return IIF( fact->answer == ADG_CONFLICT || fact->assumed || fact->reported ||
                  ( fact->planned && fact->due < todayOf() ),
               WEB_MARK_GUESS, WEB_MARK_SURE );
}

/* The day about which it is asked. */
static int64_t dayOf( const Sentence *asked )
{
   int64_t first;
   int64_t last;

   if( *asked->until != 0 && asked->savedUntil == INT64_MAX && adg_days( asked->until, &first, &last ) )
      return last;

   return IIF( asked->savedUntil != INT64_MAX, adg_day_of( asked->savedUntil ), todayOf() );
}

/* The latest experience that agrees with the answer. Its words fit the answer: "nie lubi kawy". One that is
 * about the day in question is better than one that is not, and then one that says since when it is so. The last
 * day of a matter counts also when it has passed, until the matter is settled.
 */
static const AdgExperience *latestOf( const AdgMemory *memory, const AdgStatement *one, const Sentence *asked )
{
   const xBool          duty  = isDuty( memory, one->first );
   const AdgExperience *item  = one->first;
   const AdgExperience *best  = one->first;
   const int64_t        day   = dayOf( asked );
   size_t               left  = one->count;
   int                  most  = -1;

   do
   {
      const xBool begins = duty && item->kind == ADG_DECIDED;
      const int   points = 4 * ( item->positive == ( one->fact.answer != ADG_NO ) ) +
                           2 * ( duty || ( item->begins <= day && item->ends >= day ) ) + isDated( item );

      if( !adg_belongs( memory, item, one->first ) )
         continue;
      --left;
      if( points < most && !begins )
         continue;
      best = item;
      most = points;
   }
   while( left > 0 && ( item = adg_find_between( memory, item, INT64_MIN, asked->savedUntil, one->first->subject,
                                                 one->first->relation, one->first->object ) ) != NULL );

   return best;
}

/* An answer can depend on two joined forms of a word. The records that join them are put here. */
static void putJoined( Text *to, const AdgMemory *memory, const char *word )
{
   const AdgExperience *item = NULL;

   while( ( item = adg_find( memory, item, NULL, ADG_SAME, NULL ) ) != NULL )
      if( item->positive && adg_same( memory, item->subject, word ) && adg_same( memory, item->object, word ) )
         putExperience( to, memory, item, F, T );
}

/* The answer about one statement, the number of its confirmations and every experience it comes from. All the
 * experiences of an event have the same time, so it is told once. Only the answer is put when the user wants it to be
 * short.
 */
static void putFact( Text *to, const AdgMemory *memory, const AdgStatement *one, const Sentence *asked, WebMark *mark )
{
   const AdgExperience *first   = one->first;
   const AdgExperience *item    = NULL;
   const char          *words[] = { asked->subject, asked->relation, asked->object };
   const char          *parts[] = { first->subject, first->relation, first->object };
   xBool                other[] = { F, F, F };

   for( int i = 0; i < 3; ++i )
      if( words[ i ] != NULL && adg_same( memory, words[ i ], parts[ i ] ) )
         parts[ i ] = words[ i ];
   putAnswer( to, memory, &one->fact, latestOf( memory, one, asked ), asked );
   *mark = markOf( &one->fact );
   if( brief )
      return;

   putText( to, "\n" );
   putText( to, say( SAY_HOW ) );
   while( ( item = adg_find_between( memory, item, INT64_MIN, asked->savedUntil, first->subject, first->relation,
                                     first->object ) ) != NULL )
   {
      if( !adg_belongs( memory, item, first ) )
         continue;
      putExperience( to, memory, item, F, !adg_is_event( first ) );
      other[ 0 ] = other[ 0 ] || adg_compare_text( item->subject, parts[ 0 ] ) != 0;
      other[ 1 ] = other[ 1 ] || adg_compare_text( item->relation, parts[ 1 ] ) != 0;
      other[ 2 ] = other[ 2 ] || adg_compare_text( item->object, parts[ 2 ] ) != 0;
   }
   for( int i = 0; i < 3; ++i )
      if( other[ i ] && strcmp( first->relation, ADG_SAME ) != 0 )
         putJoined( to, memory, parts[ i ] );
}

/* The same about the statement of a sentence, as it is known now. */
static void putState( Text *to, const AdgMemory *memory, const Sentence *about, WebMark *mark )
{
   const AdgExperience key = keyOf( about );
   const AdgStatement  one = adg_statement( memory, INT64_MAX, &key );

   if( one.first != NULL )
      putFact( to, memory, &one, about, mark );
}

static AdgFact factOf( const AdgMemory *memory, const Sentence *about )
{
   const AdgExperience key = keyOf( about );

   return adg_statement( memory, INT64_MAX, &key ).fact;
}

/* T is returned when it is known since when it is so, or when it was, or when it comes back. */
static xBool isDatedStatement( const AdgMemory *memory, const AdgStatement *one )
{
   const AdgExperience *item = NULL;

   if( adg_is_event( one->first ) || comesBack( one->first->object ) )
      return T;
   while( ( item = adg_find( memory, item, one->first->subject, one->first->relation, one->first->object ) ) != NULL )
      if( isDated( item ) && adg_belongs( memory, item, one->first ) )
         return T;

   return F;
}

/* "Do lekarza" is asked about, and "do lekarza o 10" is known. */
static xBool fitsObject( const AdgMemory *memory, const char *asked, const char *known )
{
   const size_t size = strlen( asked );
   char         part[ 256 ];

   if( size == 0 || adg_same( memory, asked, known ) )
      return T;
   if( size >= sizeof( part ) || strlen( known ) <= size || known[ size ] != ' ' )
      return F;
   cutText( part, sizeof( part ), known, size );

   return adg_same( memory, asked, part );
}

/* T is returned when the statement answers the question, whoever and in whatever tense has said it. */
static xBool fits( const AdgMemory *memory, const Sentence *asked, const AdgStatement *one )
{
   const AdgExperience *item = one->first;

   return ( asked->subject == NULL || adg_same( memory, asked->subject, item->subject ) ) &&
          ( asked->object == NULL || fitsObject( memory, asked->object, item->object ) ) &&
          ( *asked->with == 0 || adg_same( memory, asked->with, latestOf( memory, one, asked )->with ) ) &&
          ( asked->relation == NULL || isSameVerb( memory, asked->relation, item->relation ) );
}

/* When it is asked about a given time, "Ala była w kinie" without any time says nothing. Otherwise a question
 * about now is not answered by what was once.
 */
static xBool isTimely( const AdgMemory *memory, const Sentence *asked, const AdgStatement *one )
{
   const AdgExperience *first = one->first;
   const xBool          dated = isDatedStatement( memory, one );

   if( isTimed( asked ) )
      return dated || !isPast( first->relation );

   return dated && IIF( isPast( asked->relation ), first->begins <= todayOf(),
                        !( adg_is_event( first ) && first->ends < todayOf() && isPast( first->relation ) ) );
}

/* The first and the last day of the time in a sentence. */
static void spanOf( const Sentence *one, int64_t *first, int64_t *last )
{
   int64_t ignored;

   *first = INT64_MIN;
   *last  = INT64_MAX;
   if( *one->from != 0 )
      adg_days( one->from, first, &ignored );
   if( *one->until != 0 )
      adg_days( one->until, &ignored, last );
}

/* The statements about the time in question are added to the answers, or those with any time when the question
 * has none.
 */
static void addTimely( Answers *found, const AdgMemory *memory, const Sentence *asked )
{
   size_t        count;
   int64_t       first;
   int64_t       last;
   AdgStatement *more;

   spanOf( asked, &first, &last );
   more = IIF( isTimed( asked ), adg_answers_on( memory, first, last, asked->subject, NULL, NULL, &count ),
               adg_answers( memory, asked->savedUntil, asked->subject, NULL, NULL, &count ) );
   if( more == NULL )
      exit( 1 );
   found->all = grow( found->all, ( found->count + count + 1 ) * sizeof( AdgStatement ) );
   for( size_t i = 0; i < count; ++i )
      if( fits( memory, asked, &more[ i ] ) && isTimely( memory, asked, &more[ i ] ) )
         found->all[ found->count++ ] = more[ i ];
   found->apart = T;
   free( more );
}

/* "Co jest w szufladzie?" asks also about the things that "są w szufladzie", and "kto lubi góry?" asks
 * also about the one who says "lubię góry". The tense has to be the same.
 */
static void addPersons( Answers *found, const AdgMemory *memory, const Sentence *asked )
{
   size_t        count;
   AdgStatement *more = adg_answers( memory, asked->savedUntil, NULL, NULL, asked->object, &count );

   if( more == NULL )
      exit( 1 );
   found->all = grow( found->all, ( found->count + count + 1 ) * sizeof( AdgStatement ) );
   for( size_t i = 0; i < count; ++i )
   {
      const char     *relation = more[ i ].first->relation;
      const char     *own      = verbIn( relation );
      const AdgAnswer answer   = more[ i ].fact.answer;

      if( adg_same( memory, asked->relation, relation ) || !isSameVerb( memory, asked->relation, own ) ||
          isPast( asked->relation ) != isPast( own ) )
         continue;
      if( own != relation && answer == ADG_NO ) /* it says nothing about anyone: to nieprawda, że żaden pies nie lubi */
         continue;
      if( own != relation && answer == ADG_YES ) /* żaden pies nie lubi kąpieli */
         more[ i ].fact.answer = ADG_NO;
      found->all[ found->count++ ] = more[ i ];
      found->apart                 = T;
   }
   free( more );
}

static xBool isBe( const char *relation )
{
   return among( relation, isWords ) || among( relation, beWords );
}

/* T is returned when only one person or thing is called so: mój brat, siostra Ali, Jan Kowalski. */
static xBool isOne( const char *name )
{
   return beginsWith( name, mineWords ) || isCapital( afterWord( name ) );
}

/* "Jan jest moim bratem", "mój brat to Jan" and "mój brat ma na imię Jan" say who is who. F is returned for any other
 * statement.
 */
static xBool isWho( const AdgExperience *item, const char **described, const char **called )
{
   const xBool named = among( item->relation, nameWords ) ||
                       ( among( item->relation, isWords ) && isOne( item->subject ) && isCapital( item->object ) );

   *described = IIF( named, item->subject, item->object );
   *called    = IIF( named, item->object, item->subject );

   return named || ( isBe( item->relation ) && isOne( item->object ) );
}

/* T is returned when both names are those from the question. Any name is good for the one that was not given. */
static xBool areNames( const AdgMemory *memory, const Sentence *asked, const char *subject, const char *object )
{
   return ( asked->subject == NULL || isSameName( memory, asked->subject, subject, F ) ) &&
          ( asked->object == NULL || isSameName( memory, asked->object, object, F ) );
}

/* "Kim jest mój brat?", "jak ma na imię mój brat?", "kto jest moim bratem?" and "czy mój brat to Jan?" are answered
 * also by "Jan jest moim bratem", and "gdzie jest mój brat?" is not.
 */
static void addDescribed( Answers *found, const AdgMemory *memory, const Sentence *asked )
{
   const xBool   named = among( asked->relation, nameWords );
   const xBool   who   = asked->object != NULL || ( asked->asks != NULL && among( asked->asks, whoseWords ) );
   const char   *described, *called;
   size_t        count;
   AdgStatement *more;

   if( !named && !( who && isBe( asked->relation ) ) )
      return;
   more = adg_answers( memory, asked->savedUntil, NULL, NULL, NULL, &count );
   if( more == NULL )
      exit( 1 );
   found->all = grow( found->all, ( found->count + count + 1 ) * sizeof( AdgStatement ) );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgExperience *item  = more[ i ].first;
      xBool                again = F;

      if( more[ i ].fact.answer != ADG_YES || more[ i ].fact.ended || !isWho( item, &described, &called ) ||
          !( areNames( memory, asked, described, called ) ||
             ( !named && areNames( memory, asked, called, described ) ) ) )
         continue;
      for( size_t j = 0; j < found->count; ++j )
         again = again || found->all[ j ].first == item;
      if( again )
         continue;
      found->all[ found->count++ ] = more[ i ];
      found->apart                 = T;
   }
   free( more );
}

/* T is returned when the statement says the opposite of what is asked about. What has ended is no answer to a
 * question about now.
 */
static xBool isOpposite( const AdgStatement *one, const Sentence *asked, AdgAnswer opposite )
{
   return one->fact.answer == opposite ||
          ( opposite == ADG_NO && one->fact.ended && !isTimed( asked ) && !isPast( asked->relation ) );
}

static Answers findAnswers( const AdgMemory *memory, const Sentence *asked, AdgAnswer opposite )
{
   Answers found = { NULL, 0, F, F };
   size_t  count = 0;
   xBool   yes   = F;

   if( isTimed( asked ) && asked->savedUntil == INT64_MAX )
      addTimely( &found, memory, asked );
   else
   {
      found.all = adg_answers( memory, asked->savedUntil, asked->subject, asked->relation, asked->object,
                               &found.count );
      if( found.all == NULL )
         exit( 1 );
      if( asked->subject == NULL && asked->relation != NULL )
         addPersons( &found, memory, asked );
      if( found.count == 0 && asked->relation != NULL )
         addTimely( &found, memory, asked );
      if( asked->relation != NULL && asked->positive &&
          ( found.count == 0 || asked->subject == NULL || asked->object == NULL ) )
         addDescribed( &found, memory, asked );
   }

   /* "Czy byłam w kinie?" is not about the days on which it did not happen, when there are others. */
   for( size_t i = 0; i < found.count; ++i )
      yes = yes || found.all[ i ].fact.answer == ADG_YES;
   for( size_t i = 0; i < found.count && yes && !isTimed( asked ); )
      if( found.all[ i ].fact.answer == ADG_NO &&
          ( adg_is_event( found.all[ i ].first ) || comesBack( found.all[ i ].first->object ) ) )
      {
         --found.count;
         memmove( found.all + i, found.all + i + 1, ( found.count - i ) * sizeof( AdgStatement ) );
         found.apart = T;
      }
      else
         ++i;

   for( size_t i = 0; i < found.count; ++i )
      count += !isOpposite( &found.all[ i ], asked, opposite );
   found.opposite = found.count > 0 && count == 0;
   if( found.count > count && count > 0 )
   {
      count = 0;
      for( size_t i = 0; i < found.count; ++i )
         if( !isOpposite( &found.all[ i ], asked, opposite ) )
            found.all[ count++ ] = found.all[ i ];
      found.count = count;
      found.apart = T;
   }

   return found;
}

/* Each of the answers is put. The confirmed ones come first, and the latest of them at the top. The frame
 * is green only when all of them are confirmed, also those put before with the same mark.
 */
static void putAllFacts( Text *to, const AdgMemory *memory, const Sentence *asked, const Answers *found, WebMark *mark )
{
   for( size_t i = 0; i < found->count; ++i )
   {
      WebMark one;

      if( *mark != WEB_MARK_NONE )
         putText( to, "\n\n" );
      putFact( to, memory, &found->all[ i ], asked, &one );
      *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, one );
   }
}

/* Why a statement in a list is not sure. F is returned when there is no doubt. */
static xBool putDoubt( Text *to, const AdgFact *fact )
{
   if( fact->answer == ADG_CONFLICT )
      putText( to, say( SAY_CONFLICTING ) );
   else if( fact->assumed )
      putText( to, say( SAY_ASSUMED ) );
   else if( fact->reported )
      putText( to, say( SAY_REPORTED ) );
   else
      return F;

   return T;
}

/* A statement in one line, as it was known when it is asked about. In a list for one day the day is not repeated,
 * and in the lists of plans and of open matters it is not repeated that they are plans.
 */
static void putShort( Text *to, const AdgMemory *memory, const AdgStatement *one, const Sentence *asked )
{
   const AdgExperience *item  = latestOf( memory, one, asked );
   const xBool          plans = ( asked->form == FORM_DAY && *asked->until == 0 ) || asked->form == FORM_TASKS;
   const xBool          timed = asked->form != FORM_DAY || strcmp( item->from, asked->from ) != 0 ||
                       strcmp( item->until, asked->until ) != 0;
   AdgExperience        said  = *item;

   putText( to, "\n• " );
   said.positive = item->positive || one->fact.answer == ADG_CONFLICT;
   putStated( to, memory, &said, timed, plans );
   if( !putDoubt( to, &one->fact ) && one->fact.planned && one->fact.answer == ADG_YES && !plans )
      putText( to, say( IIF( one->fact.due < todayOf(), SAY_WAS_PLAN, SAY_PLAN ) ) );
}

/* The number of the experiences saved in the given time and all of them. The days are told when there can be more
 * than one.
 */
static void putRecords( Text *to, const AdgMemory *memory, const Sentence *asked )
{
   const AdgExperience *item  = NULL;
   size_t               count = 0;
   int64_t              first;
   int64_t              last;

   spanOf( asked, &first, &last );
   while( ( item = adg_find_between( memory, item, asked->savedFrom, asked->savedUntil, NULL, NULL, NULL ) ) != NULL )
      ++count;
   putFormat( to, say( SAY_RECORDS ), count );
   while( ( item = adg_find_between( memory, item, asked->savedFrom, asked->savedUntil, NULL, NULL, NULL ) ) != NULL )
      putExperience( to, memory, item, first != last, T );
}

/* The experiences used in an answer or in a question are noted. */
static void noteUse( Text *to, AdgMemory *memory, int64_t until, const char *subject, const char *relation,
                     const char *object )
{
   if( looking || adg_recall( memory, ( int64_t )time( NULL ), until, subject, relation, object ) )
      return;

   putText( to, "\n\n" );
   putText( to, say( SAY_RECALLS_SAVE ) );
}

/* The same for one statement. */
static void noteStatement( Text *to, AdgMemory *memory, int64_t until, const AdgExperience *one )
{
   if( looking || adg_recall_statement( memory, ( int64_t )time( NULL ), until, one ) )
      return;

   putText( to, "\n\n" );
   putText( to, say( SAY_RECALLS_SAVE ) );
}

static char *putCopy( char **room, const char *part )
{
   char *start = *room;

   if( part == NULL )
      return NULL;
   strcpy( start, part );
   *room += strlen( part ) + 1;

   return start;
}

/* The parts are copied, because those of an experience are valid only until the next change. */
static Sentence makeSentence( const char *subject, const char *relation, const char *object )
{
   Sentence sentence = NO_SENTENCE;
   char    *room     = grow( NULL, IIF( subject != NULL, strlen( subject ), 0 ) + 3 +
                                      IIF( relation != NULL, strlen( relation ), 0 ) +
                                      IIF( object != NULL, strlen( object ), 0 ) );

   sentence.text     = room;
   sentence.subject  = putCopy( &room, subject );
   sentence.relation = putCopy( &room, relation );
   sentence.object   = putCopy( &room, object );
   sentence.form     = FORM_QUESTION;

   return sentence;
}

/* The same with the person and the time. */
static Sentence sentenceOf( const AdgExperience *one )
{
   Sentence sentence = makeSentence( one->subject, one->relation, one->object );

   cutText( sentence.from, sizeof( sentence.from ), one->from, strlen( one->from ) );
   cutText( sentence.until, sizeof( sentence.until ), one->until, strlen( one->until ) );
   cutText( sentence.with, sizeof( sentence.with ), one->with, strlen( one->with ) );

   return sentence;
}

static Sentence copySentence( const Sentence *from )
{
   const AdgExperience key = keyOf( from );

   return sentenceOf( &key );
}

/* A sentence just saved is asked about. Since when it is not so does not say since when it is so. */
static Sentence doubtOf( const Sentence *from )
{
   Sentence sentence = copySentence( from );

   if( !from->positive && strcmp( from->from, from->until ) != 0 )
   {
      *sentence.from  = 0;
      *sentence.until = 0;
   }

   return sentence;
}

/* The words with which it is asked whether the statement is true. It is never asked in the words of a denied one
 * when there are others, and it is asked about now when the denied one says since when it is not so.
 */
static Sentence questionOf( const AdgMemory *memory, const AdgStatement *one, const Sentence *asked )
{
   AdgStatement yes = *one;
   Sentence     question;

   yes.fact.answer = ADG_YES;
   question        = sentenceOf( latestOf( memory, &yes, asked ) );
   if( one->fact.answer == ADG_NO && !adg_is_event( one->first ) )
   {
      *question.from  = 0;
      *question.until = 0;
   }

   return question;
}

/* What waits for an answer of the user is taken away, and nothing waits any more. */
static Pending takePending( void )
{
   const Sentence none = NO_SENTENCE;
   const Pending  all  = { unsettled, waiting, shown, kept, missing, replaced, unfinished, halfDone, openText,
                           shortened, questionId };

   unsettled  = none;
   waiting    = none;
   shown      = none;
   kept       = none;
   missing    = none;
   replaced   = none;
   unfinished = NULL;
   halfDone   = NULL;
   openText   = NULL;
   shortened  = NULL;
   questionId = 0;

   return all;
}

static void freePending( Pending *all )
{
   sentenceFree( &all->unsettled );
   sentenceFree( &all->waiting );
   sentenceFree( &all->shown );
   sentenceFree( &all->kept );
   sentenceFree( &all->missing );
   sentenceFree( &all->replaced );
   free( all->unfinished );
   free( all->halfDone );
   free( all->openText );
   free( all->shortened );
}

/* Nothing waits for an answer of the user any more. */
static void dropPending( void )
{
   Pending all = takePending();

   freePending( &all );
}

/* What was taken away waits again. */
static void putPending( const Pending *all )
{
   dropPending();
   unsettled  = all->unsettled;
   waiting    = all->waiting;
   shown      = all->shown;
   kept       = all->kept;
   missing    = all->missing;
   replaced   = all->replaced;
   unfinished = all->unfinished;
   halfDone   = all->halfDone;
   openText   = all->openText;
   shortened  = all->shortened;
   questionId = all->questionId;
}

/* A question asked by the program is noted apart from the uses in answers. */
static void noteAsked( Text *to, AdgMemory *memory, uint64_t id, AdgReaction reaction )
{
   if( adg_asked( memory, ( int64_t )time( NULL ), id, reaction ) )
      return;

   putText( to, "\n\n" );
   putText( to, say( SAY_ASKED_SAVE ) );
}

/* It is asked whether a statement is true. The statement is never written as a denied one, so that
 * yes and no can be understood in one way only. The reason can be NULL.
 */
static void putAsking( Text *to, const Sentence *about, Saying question, const char *reason )
{
   const AdgExperience key = keyOf( about );

   if( question == SAY_HAPPENED )
      putText( to, say( SAY_PASSED ) );
   putSentence( to, &key, T, T );
   putText( to, "." );
   putText( to, say( question ) );
   putText( to, "\n" );
   if( reason != NULL )
   {
      putText( to, reason );
      putText( to, "\n" );
   }
   putText( to, say( SAY_WHICH ) );
}

static xBool isPlace( const char *object )
{
   char first[ 16 ];

   cutText( first, sizeof( first ), object, strcspn( object, " " ) );

   return among( first, placeWords );
}

/* T is returned when two statements that differ only in the object are usually not true at the same
 * time, as with two homes or two passwords.
 */
static xBool excludes( const char *subject, const char *relation, const char *one, const char *other )
{
   char first[ 64 ];

   cutText( first, sizeof( first ), subject, strcspn( subject, " " ) );

   return ( among( relation, stayWords ) && isPlace( one ) && isPlace( other ) ) || among( relation, nameWords ) ||
          ( among( first, codeWords ) && ( among( relation, isWords ) || among( relation, beWords ) ) );
}

/* Nie wiem, czy Ala lubi piwo. Nie wiem, gdzie mieszka Jan. Nie wiem, kiedy Ala wraca. */
static void putNotKnown( Text *to, const Sentence *asked )
{
   const AdgExperience key   = keyOf( asked );
   const xBool         whole = asked->form == FORM_WHEN || asked->form == FORM_WITH;
   const xBool         mine  = asked->subject != NULL && ( strcmp( asked->subject, MYSELF ) == 0 ||
                                                           strcmp( asked->subject, OURSELVES ) == 0 );
   AdgExperience       one   = key;

   unknown = T;
   putText( to, say( SAY_UNKNOWN ) );
   if( whole || ( asked->subject != NULL && asked->object != NULL ) )
   {
      Text text = { NULL, 0, 0 };

      /* Nie wiem, czy lubię jazz. */
      one.object = IIF( key.object != NULL, key.object, "" );
      putSentence( &text, &one, asked->positive, T );
      putText( to, IIF( whole, asked->asks, say( SAY_UNKNOWN_IF ) ) );
      putText( to, IIF( whole, " ", "" ) );
      putText( to, text.data + IIF( mine, strlen( asked->subject ) + 1, 0 ) );
      free( text.data );
   }
   else
   {
      putText( to, IIF( asked->asks != NULL, asked->asks, say( IIF( asked->subject == NULL, SAY_WHO, SAY_WHAT ) ) ) );
      putText( to, " " );
      if( !asked->positive )
      {
         putText( to, say( SAY_NOT ) );
         putText( to, " " );
      }
      putText( to, asked->relation );
      if( !mine && ( asked->subject != NULL || *asked->object != 0 ) )
      {
         putText( to, " " );
         putText( to, IIF( asked->subject != NULL, asked->subject, asked->object ) );
      }
      if( isTimed( asked ) )
      {
         putText( to, " " );
         putWhen( to, asked->from, asked->until, T );
      }
   }
   putText( to, say( SAY_UNKNOWN_END ) );
}

/* ---------------------------------------------------------------------------------------------
   What may follow from the memory, when it gives no answer
   --------------------------------------------------------------------------------------------- */

/* So many names at most are met on the way from the subject of a question to a rule. */
#define NODES 16

/* The exceptions from so many rules are remembered during one question. */
#define RULES 8

/* A statement from which something can follow: the user has said it, and it is so now. */
typedef struct
{
   const AdgExperience *item;
   AdgFact              fact;
   const char          *name;      /* the subject without "każdy" */
   xBool                whole;     /* "każdy" or "żaden" stands before it */
   xBool                link;      /* it says what someone or something is */
   const char          *described; /* when it says who is who, this is "moim bratem" in "Jan jest moim bratem" */
   const char          *called;    /* and this is "Jan" */
} Premise;

/* What follows from a few statements: Reks jest jamnikiem, jamnik to pies, każdy pies lubi spacery. */
typedef struct
{
   const AdgExperience *all[ STEPS + 1 ]; /* the rule is the last one */
   int                  count;
   int                  steps;            /* how far the rule is from the subject of the question */
   const Premise       *rule;             /* when it is about all of a kind, and NULL when it is not */
   AdgAnswer            answer;
   const char          *relation;
   const char          *object;
   int                  certainty;
   const AdgExperience *doubt;            /* the one that can be about one only, as "lekarz ma dyżur" */
   xBool                proper;           /* the name in it has always a capital letter: Polak */
} Conclusion;

/* Those of a kind for whom a rule is not true: Burek jest psem, Burek nie lubi spacerów. */
typedef struct
{
   const Premise *rule;
   Conclusion     all[ EXAMPLES ];
   int            count;           /* the number of all of them */
   int            others;          /* the number of those for whom it is true */
} Exceptions;

/* All that is needed for one question. It is read once, with the statements about what someone is at the beginning. */
typedef struct
{
   const AdgMemory *memory;
   int64_t          until;          /* only what was known then is taken */
   Premise         *all;
   size_t           count;
   size_t           linkCount;
   const Premise  **rules;          /* those that can answer the question, see chooseRules */
   size_t           ruleCount;
   xBool            alike;          /* another form of an object is enough: spacery and spacerów */
   Exceptions       tried[ RULES ];
   int              triedCount;
} Premises;

/* One name on the way: Reks, then jamnik, then pies. */
typedef struct
{
   char                 name[ 96 ];
   const AdgExperience *path[ STEPS ];
   int                  count;         /* the number of the statements on the way */
   int                  steps;         /* the same without those that only say who is who */
   int                  certainty;
   xBool                kind;          /* it is a kind, and not one person or thing */
   xBool                proper;        /* the kind in doubt has always a capital letter */
   const AdgExperience *doubt;
} Node;

static xBool wordEnds( const char *word, const char *end )
{
   const size_t length = strcspn( word, " " );
   const size_t size   = strlen( end );

   return length > size && strncmp( word + length - size, end, size ) == 0;
}

/* In "Reks jest psem" it is said what he is, and in "jest zdrowy" and "jest w domu" it is not. An adjective can stand
 * before the name: dużym psem.
 */
static xBool isKind( const AdgExperience *item )
{
   const char *kind = item->object;

   if( among( item->relation, isWords ) )
      return T;
   if( !among( item->relation, beWords ) )
      return F;
   if( beginsWith( kind, articleWords ) )
      return *afterWord( kind ) != 0;
   if( beginsWith( kind, closedWords ) )
      return F;
   if( adg_compare_text( item->relation, "are" ) == 0 )
      return endsWith( kind, "s" );
   for( ;; kind = afterWord( kind ) )
   {
      const char *next = afterWord( kind );

      if( wordEnds( kind, "em" ) || wordEnds( kind, "ami" ) || ( wordEnds( kind, "ą" ) && !wordEnds( next, "ą" ) ) )
         return T;
      if( *next == 0 || !( wordEnds( kind, "ym" ) || wordEnds( kind, "im" ) || wordEnds( kind, "ą" ) ) )
         return F;
   }
}


/* The statements are read with what is known about each of them. What is only assumed, what others have said, what has
 * ended and what has happened once is left out, because nothing follows from it.
 */
static void readPremises( Premises *to, const AdgMemory *memory, int64_t until )
{
   size_t        count;
   AdgStatement *all = adg_answers( memory, until, NULL, NULL, NULL, &count );

   if( all == NULL )
      exit( 1 );
   memset( to, 0, sizeof( *to ) );
   to->memory = memory;
   to->until  = until;
   to->all    = grow( NULL, ( count + 1 ) * sizeof( *to->all ) );
   to->rules  = grow( NULL, ( count + 1 ) * sizeof( *to->rules ) );
   for( int pass = 0; pass < 2; ++pass )
   {
      for( size_t i = 0; i < count; ++i )
      {
         const AdgExperience *item = all[ i ].first;
         const AdgFact       *fact = &all[ i ].fact;
         Premise              one  = { .item = item, .fact = *fact };

         if( fact->certainty == 0 || fact->ended || fact->planned || adg_is_event( item ) )
            continue;
         if( !isWho( item, &one.described, &one.called ) )
            one.described = NULL;
         one.link = fact->answer == ADG_YES && ( one.described != NULL || isKind( item ) );
         if( IIF( pass == 0, !one.link, one.link ) )
            continue;
         one.name               = nameOf( item->subject );
         one.whole              = isWhole( item->subject );
         to->all[ to->count++ ] = one;
      }
      to->linkCount = IIF( pass == 0, to->count, to->linkCount );
   }
   free( all );
}

static void freePremises( Premises *all )
{
   free( all->all );
   free( all->rules );
}

/* T is returned when nobody else is described with the same words. With two brothers "mój brat" can be any of them. */
static xBool isOnly( const Premises *known, const Premise *link )
{
   char first[ 96 ], second[ 96 ];

   cutText( first, sizeof( first ), link->called, strcspn( link->called, " " ) );
   for( size_t i = 0; i < known->linkCount; ++i )
   {
      const Premise *other = &known->all[ i ];

      /* "Ma na imię Jan" and "nazywa się Nowak" are about one person. */
      if( other->described == NULL || !isSameName( known->memory, link->described, other->described, F ) ||
          ( among( other->item->relation, nameWords ) && among( link->item->relation, nameWords ) &&
            !isSameVerb( known->memory, other->item->relation, link->item->relation ) ) )
         continue;
      cutText( second, sizeof( second ), other->called, strcspn( other->called, " " ) );
      if( !isSameName( known->memory, first, second, F ) )
         return F;
   }

   return T;
}

/* T is returned when it is said about many: psy lubią spacery. */
static xBool isPlural( const char *subject, const char *relation )
{
   return wordEnds( relation, "ą" ) || among( relation, areWords ) ||
          ( language == 0 && endsWith( subject, "s" ) && !endsWith( relation, "s" ) && !isPast( relation ) );
}

/* T is returned when it is said about all of a kind: każdy pies lubi spacery, psy lubią spacery, jamnik to pies. "Pies
 * lubi spacery" can be said about one dog, and so can "psy szczekały" about some of them.
 */
static xBool isGeneral( const Premise *one )
{
   const AdgExperience *item = one->item;

   return one->whole || ( among( item->relation, isWords ) && !isOne( item->object ) ) ||
          ( isPlural( item->subject, item->relation ) && !isPast( item->relation ) );
}

/* What a statement says about each one of the kind. "Nie każdy pies lubi spacery" says nothing about Reks. */
static AdgAnswer answerForEach( const AdgExperience *rule, AdgAnswer answer )
{
   const xBool none = beginsWith( rule->subject, noneWords );

   if( none || adg_compare_text( rule->subject, "nobody" ) == 0 ) /* nobody likes taxes */
      return IIF( answer == IIF( none && verbIn( rule->relation ) == rule->relation, ADG_NO, ADG_YES ), ADG_NO,
                  ADG_UNKNOWN );
   if( beginsWith( rule->subject, wholeWords ) )
      return IIF( answer == ADG_YES, ADG_YES, ADG_UNKNOWN );

   return answer;
}

/* T is returned when both say the same about now, or both about the past. */
static xBool isSameRelation( const AdgMemory *memory, const char *first, const char *second )
{
   first  = verbIn( first );
   second = verbIn( second );

   return adg_same( memory, first, second ) || ( isBe( first ) && isBe( second ) ) ||
          ( isSameVerb( memory, first, second ) && isPast( first ) == isPast( second ) );
}

static xBool isSameObject( const Premises *known, const char *asked, const AdgExperience *rule )
{
   return asked == NULL || fitsObject( known->memory, asked, rule->object ) ||
          ( isBe( verbIn( rule->relation ) ) && isSameName( known->memory, asked, rule->object, T ) ) ||
          ( known->alike && adg_alike( asked, rule->object ) );
}

/* T is returned when it is known about the whole kind what this statement says about one: każdy lekarz ma dyżur, nie
 * każdy lekarz ma dyżur.
 */
static xBool isKnownForAll( const Premises *known, const Premise *one )
{
   for( size_t i = 0; i < known->count; ++i )
   {
      const Premise *other = &known->all[ i ];

      if( other->whole && isSameName( known->memory, one->name, other->name, F ) &&
          isSameRelation( known->memory, one->item->relation, other->item->relation ) &&
          isSameObject( known, one->item->object, other->item ) )
         return T;
   }

   return F;
}

/* The name is added when it is not there yet. A way without a doubt is better than one with a doubt. */
static void addNode( const AdgMemory *memory, Node nodes[ NODES ], int *count, const Node *one )
{
   for( int i = 0; i < *count; ++i )
      if( nodes[ i ].kind == one->kind && ( nodes[ i ].doubt == NULL || one->doubt != NULL ) &&
          isSameName( memory, nodes[ i ].name, one->name, F ) )
         return;
   if( *count < NODES )
      nodes[ ( *count )++ ] = *one;
}

/* T is returned when the first word can be an adjective before the next one: dużym psem, mały pies, dobra lekarka. In
 * English only the last word is the name.
 */
static xBool isAdjective( const char *phrase )
{
   static const char *ends[] = { "ym", "im", "y", "i", "e", NULL };
   const char        *next   = afterWord( phrase );

   if( *next == 0 )
      return F;
   if( language == 0 || beginsWith( phrase, mineWords ) || ( wordEnds( phrase, "a" ) && wordEnds( next, "a" ) ) ||
       ( wordEnds( phrase, "ą" ) && wordEnds( next, "ą" ) ) )
      return T;
   for( int i = 0; ends[ i ] != NULL; ++i )
      if( wordEnds( phrase, ends[ i ] ) )
         return T;

   return F;
}

/* "Małym psem domowym" is the name of three kinds: this one, pies domowy and pies. "Moim psem" is the name of one dog,
 * and it says that he is a dog.
 */
static void addKinds( const AdgMemory *memory, Node nodes[ NODES ], int *count, Node from, const char *phrase )
{
   from.kind = T;
   if( beginsWith( phrase, articleWords ) )
      phrase = afterWord( phrase );
   for( ;; phrase = afterWord( phrase ) )
   {
      const xBool mine = beginsWith( phrase, mineWords );

      if( !isOne( phrase ) )
      {
         cutText( from.name, sizeof( from.name ), phrase, strlen( phrase ) );
         addNode( memory, nodes, count, &from );
      }
      if( !mine && *afterWord( phrase ) != 0 && !( isOne( phrase ) && isCapital( phrase ) ) )
      {
         cutText( from.name, sizeof( from.name ), phrase, strcspn( phrase, " " ) );
         addNode( memory, nodes, count, &from );
      }
      if( !isAdjective( phrase ) )
         return;
   }
}

/* What the statement says about the name is added. */
static void followLink( const Premises *known, Node nodes[ NODES ], int *count, int at, const Premise *link )
{
   const AdgMemory     *memory = known->memory;
   const AdgExperience *item   = link->item;
   const xBool          first  = isSameName( memory, nodes[ at ].name, link->name, F );
   Node                 next;

   /* Who is who is said about one only, and it can be read from both sides. */
   if( !first && ( link->described == NULL || nodes[ at ].kind ||
                   !isSameName( memory, nodes[ at ].name, item->object, F ) ) )
      return;
   next = nodes[ at ];
   if( next.kind && among( item->relation, nameWords ) )
      return;
   if( next.kind && !isGeneral( link ) )
   {
      if( isKnownForAll( known, link ) )
         return;
      next.proper = IIF( next.doubt != NULL, next.proper, isCapital( next.name ) );
      next.doubt  = IIF( next.doubt != NULL, next.doubt, item );
   }
   next.path[ next.count++ ] = item;
   next.certainty            = next.certainty * IIF( link->fact.certainty < 90, link->fact.certainty, 90 ) / 100;

   if( link->described != NULL && !next.kind && isOnly( known, link ) )
   {
      const char *name = IIF( first, item->object, link->name );

      cutText( next.name, sizeof( next.name ), name, strlen( name ) );
      addNode( memory, nodes, count, &next );
   }
   ++next.steps;
   if( IIF( first, isKind( item ), isOne( link->name ) || among( item->relation, nameWords ) ) )
      addKinds( memory, nodes, count, next, IIF( first, item->object, link->name ) );
}

/* All that the subject is, with the way that leads there. The nearest names come first. */
static int findNodes( const Premises *known, const char *subject, xBool kind, Node nodes[ NODES ] )
{
   Node start = { .certainty = 100, .kind = kind };
   int  count = 0;

   cutText( start.name, sizeof( start.name ), nameOf( subject ), strlen( nameOf( subject ) ) );
   addNode( known->memory, nodes, &count, &start );
   if( *afterWord( start.name ) != 0 )
      addKinds( known->memory, nodes, &count, start, start.name );
   for( int i = 0; i < count; ++i )
      for( size_t j = 0; j < known->linkCount && nodes[ i ].count < STEPS; ++j )
         followLink( known, nodes, &count, i, &known->all[ j ] );

   return count;
}

/* "Kraków nie ma ratusza" says enough about "Kraków ma ratusz". */
static xBool isNearlyKnown( const AdgMemory *memory, const char *subject, const char *relation, const char *object )
{
   const char          *word;
   const char          *other;
   const AdgExperience *item = adg_similar( memory, subject, relation, object, &word, &other );

   return item != NULL && adg_same( memory, item->subject, subject );
}

/* "Wszyscy" are people, so nothing follows from it about a telephone. */
static xBool isPerson( const char *name )
{
   return isCapital( name ) || beginsWith( name, mineWords ) || among( name, ownNames );
}

/* T is returned when it is asked about a whole kind: czy każdy pies lubi spacery? Czy psy lubią spacery? */
static xBool isAskedOfAll( const Sentence *asked )
{
   return isWhole( asked->subject ) || ( asked->relation != NULL && isPlural( asked->subject, asked->relation ) );
}

/* T is returned when it is known whether it is so for the subject itself. No conclusion replaces it. */
static xBool isSaid( const Premises *known, const char *subject, const char *relation, const char *object )
{
   return adg_ask_at( known->memory, known->until, subject, relation, object ).answer != ADG_UNKNOWN ||
          isNearlyKnown( known->memory, subject, relation, object );
}

/* Of the conclusions about one object the nearest is kept, because more is known about jamnik than about pies. When two
 * equally near ones contradict each other, both are kept. What can be about one only is put in doubtful.
 */
static void addConclusion( const AdgMemory *memory, Conclusion found[ EXAMPLES ], int *count, const Conclusion *one,
                           Conclusion *doubtful )
{
   if( one->doubt != NULL )
   {
      if( doubtful->count == 0 || one->steps < doubtful->steps )
         *doubtful = *one;
      return;
   }
   for( int i = 0; i < *count; )
   {
      Conclusion *other = &found[ i ];

      if( !adg_same( memory, other->object, one->object ) || !adg_same( memory, other->relation, one->relation ) )
      {
         ++i;
         continue;
      }
      if( other->steps < one->steps ||
          ( other->steps == one->steps && other->answer == one->answer && other->certainty >= one->certainty ) )
         return;
      if( other->steps == one->steps && other->answer != one->answer )
      {
         ++i;
         continue;
      }
      --*count;
      memmove( other, other + 1, ( size_t )( *count - i ) * sizeof( *other ) );
   }
   if( *count < EXAMPLES )
      found[ ( *count )++ ] = *one;
}

/* Those for whom the rule is not true are found, with what says that they are of this kind. */
static void readExceptions( const Premises *known, const Premise *rule, AdgAnswer answer, Exceptions *found )
{
   const AdgMemory *memory = known->memory;
   const Premise   *seen[ 32 ];
   int              tried  = 0;

   memset( found, 0, sizeof( *found ) );
   found->rule = rule;
   for( size_t i = 0; i < known->count && tried < 32; ++i )
   {
      const Premise       *one   = &known->all[ i ];
      const AdgExperience *item  = one->item;
      xBool                again = F;
      Node                 nodes[ NODES ];
      int                  number;

      if( !isSameRelation( memory, rule->item->relation, item->relation ) || isGeneral( one ) ||
          !( isSameObject( known, rule->item->object, item ) || adg_alike( rule->item->object, item->object ) ) ||
          ( *rule->name == 0 && !isPerson( item->subject ) ) )
         continue;
      for( int j = 0; j < tried; ++j )
         again = again || adg_same( memory, seen[ j ]->item->subject, item->subject );
      if( again )
         continue;
      seen[ tried++ ] = one;
      number          = findNodes( known, item->subject, F, nodes );
      for( int j = 0; j < number; ++j )
      {
         if( *rule->name != 0 && ( !nodes[ j ].kind || nodes[ j ].doubt != NULL ||
                                   !isSameName( memory, nodes[ j ].name, rule->name, F ) ) )
            continue;
         if( one->fact.answer == answer )
            ++found->others;
         else if( found->count++ < EXAMPLES )
         {
            Conclusion *put = &found->all[ found->count - 1 ];

            memcpy( put->all, nodes[ j ].path, sizeof( nodes[ j ].path ) );
            put->count               = nodes[ j ].count;
            put->all[ put->count++ ] = item;
            put->answer              = one->fact.answer;
            put->relation            = item->relation;
            put->object              = item->object;
         }
         break;
      }
   }
}

/* The same for a rule from the memory. It is looked at once for a question. */
static const Exceptions *exceptionsOf( Premises *known, const Premise *rule, AdgAnswer answer )
{
   Exceptions *last;

   for( int i = 0; i < known->triedCount; ++i )
      if( known->tried[ i ].rule == rule )
         return &known->tried[ i ];
   if( known->triedCount < RULES )
      ++known->triedCount;
   last = &known->tried[ known->triedCount - 1 ];
   readExceptions( known, rule, answer, last );

   return last;
}

/* T is returned when the statement tells what was asked: "gdzie jest" is about a place, "kim jest" about a name and
 * "jaki jest" about neither of them.
 */
static xBool tellsWhat( const Sentence *asked, const AdgExperience *item )
{
   static const char *whereWords[] = { "gdzie", "where", NULL };
   const xBool        place        = isPlace( item->object );

   if( asked->object != NULL || asked->relation == NULL || !isBe( verbIn( item->relation ) ) )
      return T;
   if( asked->asks == NULL || among( asked->asks, whereWords ) )
      return place;

   return !place && among( asked->asks, whoseWords ) == isKind( item );
}

/* The statements that can answer the question are chosen: about anybody, but with the same verb and the same object. */
static void chooseRules( Premises *known, const Sentence *asked )
{
   known->ruleCount = 0;
   for( size_t i = 0; i < known->count; ++i )
   {
      const AdgExperience *item = known->all[ i ].item;

      if( IIF( asked->relation != NULL, isSameRelation( known->memory, asked->relation, item->relation ),
               !among( item->relation, nameWords ) ) &&
          tellsWhat( asked, item ) && isSameObject( known, asked->object, item ) )
         known->rules[ known->ruleCount++ ] = &known->all[ i ];
   }
}

/* F is returned for a statement that is on the way already. "Każdy lekarz jest zajęty" would say "zajęty" also about
 * Anna, so about a kind it only confirms what was asked about.
 */
static xBool canFollow( const Node *node, xBool kind, const Sentence *asked, const AdgExperience *item )
{
   for( int i = 0; i < node->count; ++i )
      if( node->path[ i ] == item )
         return F;

   return !kind || asked->object != NULL || !isBe( verbIn( item->relation ) );
}

/* In "what does Rex like?" the verb has another form than in the answer: Rex likes walks. */
static const char *relationFor( const Sentence *asked, const AdgExperience *item )
{
   if( asked->relation == NULL || ( language == 0 && endsWith( item->relation, "s" ) &&
                                    !among( asked->subject, ownNames ) && !isAskedOfAll( asked ) ) )
      return verbIn( item->relation );

   return asked->relation;
}

/* The ways by which the subject of the question leads to one of the chosen statements: Reks jest jamnikiem, jamnik to
 * pies, każdy pies lubi spacery, so Reks probably likes walks. What is known about the subject itself is never
 * replaced, and it is left out only when said is T. The conclusions are found anew for every question and never saved,
 * and nothing else follows from them. The certainty is the product of all the statements, each taken as 90 at most, so
 * it is never higher than the least of them, and it only chooses the better of two conclusions. The number of
 * conclusions is returned.
 *
 * "Lekarz ma dyżur" can be about one doctor, so nothing follows from it about another one. Such a way is put in
 * doubtful, and it can be asked about, see askWhich.
 */
static int findWays( Premises *known, const Sentence *asked, xBool said, Conclusion found[ EXAMPLES ],
                     Conclusion *doubtful )
{
   const AdgMemory *memory = known->memory;
   const xBool      any    = known->ruleCount > 0 || ( asked->relation != NULL && isBe( asked->relation ) );
   Node             nodes[ NODES ];
   int              count  = 0;
   int              left   = 64; /* a big memory can have thousands of rules, and only some of them are looked at */
   int              last   = IIF( any, findNodes( known, asked->subject, isAskedOfAll( asked ), nodes ), 0 );

   memset( doubtful, 0, sizeof( *doubtful ) );
   for( int i = 0; i < last; ++i )
   {
      const Node *node = &nodes[ i ];
      Conclusion  way  = { .count = node->count, .steps = node->steps, .certainty = node->certainty,
                           .doubt = node->doubt, .proper = node->proper, .relation = asked->relation,
                           .object = asked->object };

      memcpy( way.all, node->path, sizeof( node->path ) );

      /* Reks jest jamnikiem and jamnik to pies say already that Reks jest psem. */
      if( asked->object != NULL && asked->relation != NULL && isBe( asked->relation ) && node->count > 0 &&
          isSameName( memory, nameOf( asked->object ), node->name, F ) &&
          !( said && isSaid( known, asked->subject, asked->relation, asked->object ) ) )
      {
         way.answer = ADG_YES;
         addConclusion( memory, found, &count, &way, doubtful );
         continue;
      }

      for( size_t j = 0; j < known->ruleCount && left > 0; ++j )
      {
         const Premise       *rule  = known->rules[ j ];
         const AdgExperience *item  = rule->item;
         const xBool          every = i == 0 && asked->relation != NULL && isPerson( asked->subject ) &&
                                      among( item->subject, allWords );
         Conclusion           one;
         xBool                all;
         xBool                doubt;

         if( ( !every && !isSameName( memory, node->name, rule->name, F ) ) ||
             ( node->count == 0 && adg_same( memory, item->subject, asked->subject ) ) ||
             !canFollow( node, node->kind || every, asked, item ) )
            continue;
         one        = way;
         one.steps  = IIF( every, STEPS + 1, one.steps ); /* what is known about a kind is nearer */
         all        = isGeneral( rule );
         doubt      = node->doubt != NULL || ( node->kind && !all );
         one.answer = answerForEach( item, rule->fact.answer );
         if( one.answer == ADG_UNKNOWN || ( node->kind && !all && isPast( item->relation ) ) )
            continue;

         /* One question is enough, and so are a few conclusions when nothing is given to compare them with. */
         if( IIF( doubt, asked->relation == NULL || ( doubtful->count > 0 && doubtful->steps <= node->steps ),
                  asked->object == NULL && count == EXAMPLES ) )
            continue;
         --left;
         one.object   = IIF( asked->object != NULL, asked->object, item->object );
         one.relation = relationFor( asked, item );
         if( said && isSaid( known, asked->subject, one.relation, one.object ) )
            continue;
         if( node->kind && !all )
         {
            if( isKnownForAll( known, rule ) )
               continue;
            one.proper = IIF( one.doubt != NULL, one.proper, isCapital( node->name ) );
            one.doubt  = IIF( one.doubt != NULL, one.doubt, item );
         }
         one.rule = IIF( all, rule, NULL );

         /* What is not true about most of them is no rule any more, unless the user has settled it. */
         if( said && one.rule != NULL && one.doubt == NULL )
         {
            const Exceptions *against = exceptionsOf( known, rule, one.answer );

            left -= 7;
            if( against->count > 1 && against->count > against->others && rule->fact.certainty < 100 )
               continue;
         }
         one.all[ one.count++ ] = item;
         one.certainty          = one.certainty * IIF( rule->fact.certainty < 90, rule->fact.certainty, 90 ) / 100;
         addConclusion( memory, found, &count, &one, doubtful );
      }
   }

   return count;
}

static int conclude( Premises *known, const Sentence *asked, xBool said, Conclusion found[ EXAMPLES ],
                     Conclusion *doubtful )
{
   int wanted = 0;
   int count;

   memset( doubtful, 0, sizeof( *doubtful ) );
   if( asked->subject == NULL || isTimed( asked ) )
      return 0;

   /* One dog that does not like walks is enough for "czy każdy pies lubi spacery?" */
   if( beginsWith( asked->subject, wholeWords ) && asked->relation != NULL && asked->object != NULL )
   {
      const AdgExperience key     = keyOf( asked );
      const Premise       rule    = { .item = &key, .name = nameOf( asked->subject ), .whole = T };
      Exceptions          against;

      readExceptions( known, &rule, ADG_YES, &against );
      if( against.count > 0 && !( said && isSaid( known, asked->subject, asked->relation, asked->object ) ) )
      {
         found[ 0 ]          = against.all[ 0 ];
         found[ 0 ].answer   = ADG_NO;
         found[ 0 ].relation = asked->relation;
         found[ 0 ].object   = asked->object;
         return 1;
      }
   }
   chooseRules( known, asked );
   count = findWays( known, asked, said, found, doubtful );

   /* "Co lubi Reks?" is about what he likes. What he does not like is told when nothing else is known. */
   for( int i = 0; i < count && asked->object == NULL; ++i )
      wanted += found[ i ].answer == IIF( asked->positive, ADG_YES, ADG_NO );
   for( int i = 0; i < count && wanted > 0; )
      if( found[ i ].answer != IIF( asked->positive, ADG_YES, ADG_NO ) )
      {
         --count;
         memmove( &found[ i ], &found[ i + 1 ], ( size_t )( count - i ) * sizeof( *found ) );
      }
      else
         ++i;

   return count;
}

/* The user has said that two words are the same, and without it nothing would follow. */
static void putJoint( Text *to, const AdgMemory *memory, const char *first, const char *second )
{
   if( adg_compare_text( first, second ) != 0 && adg_same( memory, first, second ) )
      putJoined( to, memory, second );
}

/* When two conclusions contradict each other, both are shown. */
static void putConclusions( Text *to, AdgMemory *memory, Premises *known, const Sentence *asked,
                            const Conclusion found[ EXAMPLES ], int count, WebMark *mark )
{
   for( int i = 0; i < count; ++i )
   {
      const Conclusion    *this = &found[ i ];
      const AdgExperience *last = this->all[ this->count - 1 ];
      AdgExperience        one  = keyOf( asked );

      if( i > 0 )
         putText( to, "\n\n" );
      *mark        = WEB_MARK_GUESS;
      one.relation = ( char * )this->relation;
      one.object   = ( char * )this->object;
      putText( to, say( IIF( this->answer == ADG_YES, SAY_PROBABLY_YES, SAY_PROBABLY_NO ) ) );
      putSentence( to, &one, this->answer == ADG_YES, F );
      putText( to, IIF( brief, say( SAY_ONLY_FOLLOWS ), ".\n" ) );
      if( brief )
         continue;
      putText( to, say( SAY_FOLLOWS ) );
      for( int j = 0; j < this->count; ++j )
         putExperience( to, memory, this->all[ j ], F, T );
      for( int j = 1; j < this->count; ++j )
         putJoint( to, memory, nameOf( this->all[ j - 1 ]->object ), nameOf( this->all[ j ]->subject ) );
      putJoint( to, memory, this->relation, verbIn( last->relation ) );
      putJoint( to, memory, this->object, last->object );
      if( this->rule != NULL )
      {
         const Exceptions *against = exceptionsOf( known, this->rule, this->answer );

         if( against->count > 0 )
         {
            putText( to, "\n" );
            putText( to, say( SAY_EXCEPTIONS ) );
         }
         for( int j = 0; j < against->count && j < EXAMPLES; ++j )
            putExperience( to, memory, against->all[ j ].all[ against->all[ j ].count - 1 ], F, T );
      }
   }

   /* Every statement is noted once, also when two conclusions come from it. */
   for( int i = 0; i < count; ++i )
      for( int j = 0; j < found[ i ].count; ++j )
      {
         xBool again = F;

         for( int k = 0; k < i; ++k )
            for( int l = 0; l < found[ k ].count; ++l )
               again = again || found[ k ].all[ l ] == found[ i ].all[ j ];
         if( !again )
            noteStatement( to, memory, asked->savedUntil, found[ i ].all[ j ] );
      }
}

/* What follows from the memory is put. F is returned when nothing does. */
static xBool putFollowing( Text *to, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   Premises   known;
   Conclusion found[ EXAMPLES ];
   Conclusion doubtful;
   int        count;

   readPremises( &known, memory, asked->savedUntil );
   count = conclude( &known, asked, T, found, &doubtful );
   putConclusions( to, memory, &known, asked, found, count, mark );
   freePremises( &known );

   return count > 0;
}

/* One line of what follows, with the statements it comes from: • Reks lubi spacery (Reks jest psem; każdy pies lubi
 * spacery).
 */
static void putLikely( Text *to, const AdgMemory *memory, const Conclusion *one, int until, const char *line,
                       xBool first )
{
   if( first )
   {
      putText( to, "\n\n" );
      putText( to, say( SAY_LIKELY ) );
   }
   putText( to, "\n• " );
   putText( to, line );
   for( int i = 0; i < until; ++i )
   {
      putText( to, IIF( i == 0, " (", "; " ) );
      putStated( to, memory, one->all[ i ], T, F );
   }
   putText( to, IIF( until > 0, ")", "" ) );
}

/* After what is known comes what follows from it. To "co lubi Reks?" these are other things, to "kto lubi spacery?"
 * others of whom a rule says it, and to "co wiesz o Reksie?" the rules about what he is. What cannot be true together
 * with a known answer is left out, as a second home is.
 */
static void putLikelyToo( Text *to, const AdgMemory *memory, const Sentence *asked, const Answers *answers,
                          WebMark *mark )
{
   const AdgAnswer wanted  = IIF( asked->positive, ADG_YES, ADG_NO );
   const xBool     about   = asked->form == FORM_ABOUT;
   const xBool     anybody = asked->subject == NULL;
   Sentence        one     = *asked;
   Text            line    = { NULL, 0, 0 };
   int             put     = 0;
   size_t          tries   = 1;
   size_t          tried   = 0;
   xBool           general = !anybody;
   Premises        known;
   Conclusion      found[ EXAMPLES ];
   Conclusion      doubtful;

   readPremises( &known, memory, INT64_MAX );
   one.relation = IIF( about, NULL, asked->relation );
   chooseRules( &known, &one );

   /* Without a rule about a whole kind nobody else can be found. */
   for( size_t i = 0; i < known.ruleCount && !general; ++i )
      general = isGeneral( known.rules[ i ] );
   if( anybody )
      tries = IIF( general, known.linkCount, 0 );

   for( size_t i = 0; i < tries && tried < 64 && put < EXAMPLES; ++i )
   {
      int count;

      if( anybody )
      {
         const Premise *link  = &known.all[ i ];
         xBool          again = link->whole || isPlural( link->item->subject, link->item->relation );

         one.subject = link->item->subject;
         for( size_t j = 0; j < i && !again; ++j )
            again = adg_same( memory, one.subject, known.all[ j ].item->subject );
         if( again )
            continue;
      }
      ++tried;
      count = findWays( &known, &one, T, found, &doubtful );
      for( int j = 0; j < count && put < EXAMPLES; ++j )
      {
         const Premise *rule = found[ j ].rule;
         AdgExperience  key  = keyOf( &one );
         xBool          fits = IIF( about, T, found[ j ].answer == wanted &&
                                              ( !anybody || ( rule != NULL && *rule->name != 0 ) ) );

         for( size_t k = 0; k < answers->count && !anybody && !about; ++k )
            fits = fits && !excludes( one.subject, one.relation, answers->all[ k ].first->object, found[ j ].object );
         if( !fits )
            continue;
         line.length = 0;
         if( anybody )
            putText( &line, one.subject );
         else if( about )
            putStated( &line, memory, found[ j ].all[ found[ j ].count - 1 ], T, F );
         else
         {
            key.relation = ( char * )found[ j ].relation;
            key.object   = ( char * )found[ j ].object;
            putSentence( &line, &key, asked->positive, F );
         }
         putLikely( to, memory, &found[ j ], found[ j ].count - ( anybody || about ), line.data, put == 0 );
         ++put;
         *mark = WEB_MARK_GUESS;
      }
   }
   free( line.data );
   freePremises( &known );
}

/* The user has said something else than what follows from the memory: Burek nie lubi spacerów, when every dog likes
 * them. Nothing is changed by the program. It is asked whether the rule is still true, and after yes Burek is an
 * exception. F is returned when nothing else follows.
 */
static xBool askRule( Text *to, const AdgMemory *memory, const Sentence *one )
{
   const AdgExperience key   = keyOf( one );
   const AdgAnswer     said  = answerForEach( &key, IIF( one->positive, ADG_YES, ADG_NO ) );
   const Premise       rule  = { .item = &key, .name = nameOf( one->subject ), .whole = T };
   const Conclusion   *other = NULL;
   int                 count = 0;
   Premises            known;
   Conclusion          found[ EXAMPLES ];
   Conclusion          doubtful;
   Exceptions          against;

   readPremises( &known, memory, INT64_MAX );
   known.alike = T;
   if( !isWhole( one->subject ) )
      count = conclude( &known, one, F, found, &doubtful );
   else if( said != ADG_UNKNOWN )
   {
      readExceptions( &known, &rule, said, &against );
      other = IIF( against.count > 0, &against.all[ 0 ], NULL );
   }
   for( int i = 0; i < count && other == NULL; ++i )
      other = IIF( found[ i ].answer != said, &found[ i ], NULL );
   if( other != NULL )
   {
      putText( to, "\n\n" );
      putText( to, say( SAY_OTHERWISE_FOLLOWS ) );
      for( int i = 0; i < other->count; ++i )
         putExperience( to, memory, other->all[ i ], F, T );
      putText( to, "\n\n" );
      dropPending();
      unsettled = IIF( isWhole( one->subject ), copySentence( one ), sentenceOf( other->all[ other->count - 1 ] ) );
      putAsking( to, &unsettled, IIF( isWhole( one->subject ), SAY_TRUE, SAY_STILL ), NULL );
   }
   freePremises( &known );

   return other != NULL;
}

/* "Który lekarz ma dyżur? Odpowiedz: każdy, Anna albo inny." The sentence says it about every one, and who is the one
 * from the question.
 */
static void putWhich( Text *to, const Sentence *general, const char *who )
{
   static const char *words[][ 4 ] = { { "każdy", "Który", "każdy", "inny" },  { "każda", "Która", "każda", "inna" },
                                       { "każde", "Które", "każde", "inne" },  { "żaden", "Który", "każdy", "inny" },
                                       { "żadna", "Która", "każda", "inna" },  { "żadne", "Które", "każde", "inne" },
                                       { "every", "Which", "every one", "another one" } };
   char               first[ 16 ];
   int                row = 0;

   cutText( first, sizeof( first ), general->subject, strcspn( general->subject, " " ) );
   while( row < 6 && adg_compare_text( first, words[ row ][ 0 ] ) != 0 )
      ++row;
   putText( to, words[ row ][ 1 ] );
   putText( to, " " );
   putText( to, nameOf( general->subject ) );
   putText( to, " " );
   putText( to, general->relation );
   putText( to, IIF( *general->object != 0, " ", "" ) );
   putText( to, general->object );
   putText( to, say( SAY_CHOOSE ) );
   putText( to, words[ row ][ 2 ] );
   putText( to, ", " );
   putText( to, IIF( adg_compare_text( who, MYSELF ) == 0, "ja", who ) );
   putText( to, say( SAY_OR ) );
   putText( to, words[ row ][ 3 ] );
   putText( to, "." );
}

/* Nothing follows from "lekarz ma dyżur" before it is known which doctor is meant. It is asked once, and the reply is
 * kept, see takeWhich. F is returned when it cannot be asked.
 */
static xBool askWhich( Text *to, AdgMemory *memory, const Sentence *asked, const Conclusion *one )
{
   static const char *every[ 2 ][ 3 ] = { { "Każdy ", "Każda ", "Każde " }, { "Żaden ", "Żadna ", "Żadne " } };
   Text               subject         = { NULL, 0, 0 };
   Text               relation        = { NULL, 0, 0 };
   Sentence           question;
   AdgExperience      rule;
   xBool              denied;
   const char        *name;

   if( one->count == 0 || looking || asked->form != FORM_QUESTION || isAskedOfAll( asked ) )
      return F;
   rule   = *one->doubt;
   denied = adg_ask_at( memory, asked->savedUntil, rule.subject, rule.relation, rule.object ).answer == ADG_NO;
   if( language == 0 && denied )
      return F;

   name = nameOf( rule.subject );
   putText( &subject, IIF( language == 0, "Every ", every[ denied ][ genderOf( name ) ] ) );
   putText( &subject, name );
   if( !one->proper )
      makeSmall( subject.data + subject.length - strlen( name ) );
   putText( &relation, IIF( denied, "nie ", "" ) );
   putText( &relation, rule.relation );

   putNotKnown( to, asked );
   if( !brief )
   {
      putText( to, "\n\n" );
      putText( to, say( SAY_MAY_FOLLOW ) );
      for( int i = 0; i < one->count; ++i )
         putExperience( to, memory, one->all[ i ], F, T );
   }
   putText( to, IIF( brief, " ", "\n\n" ) );

   question            = copySentence( asked );
   question.form       = asked->form;
   question.positive   = asked->positive;
   question.savedUntil = asked->savedUntil;
   dropPending();
   unsettled      = makeSentence( subject.data, relation.data, rule.object );
   unsettled.wait = WAIT_WHICH;
   waiting        = question;

   /* Another name can be the whole reply. */
   missing          = makeSentence( NULL, rule.relation, rule.object );
   missing.positive = !denied;
   putWhich( to, &unsettled, waiting.subject );
   for( int i = 0; i < one->count; ++i )
      noteStatement( to, memory, asked->savedUntil, one->all[ i ] );
   free( subject.data );
   free( relation.data );

   return T;
}

/* T is returned for two words that only look like two forms of one, and nobody has said yet whether they are. */
static xBool isOpenPair( const AdgMemory *memory, const char *word, const char *other )
{
   return adg_alike( word, other ) && adg_find( memory, NULL, word, ADG_SAME, other ) == NULL;
}

/* Two forms of a word are looked for that would give a conclusion if they were the same: spacer and spacery. */
static xBool findForms( const AdgMemory *memory, const Sentence *asked, const char **word, const char **other )
{
   static char name[ 96 ];
   Premises    known;
   Node        nodes[ NODES ];
   int         number;
   xBool       found = F;

   if( asked->form != FORM_QUESTION || asked->subject == NULL || asked->relation == NULL )
      return F;

   readPremises( &known, memory, INT64_MAX );
   number = findNodes( &known, asked->subject, isAskedOfAll( asked ), nodes );
   for( int i = 0; i < number && !found; ++i )
      for( size_t j = 0; j < known.count && !found; ++j )
      {
         const Premise *rule = &known.all[ j ];
         const char    *verb = verbIn( rule->item->relation );
         const char    *first[ 3 ];
         const char    *second[ 3 ];
         int            count = 0;

         /* Most of the names have not even the same letter at the beginning. */
         if( !isSameName( memory, nodes[ i ].name, rule->name, F ) )
         {
            if( ( *nodes[ i ].name | 32 ) != ( *rule->name | 32 ) || !adg_alike( nodes[ i ].name, rule->name ) )
               continue;
            first[ count ]    = nodes[ i ].name;
            second[ count++ ] = rule->name;
         }
         if( adg_same( memory, rule->item->subject, asked->subject ) )
            continue;
         if( !isSameRelation( memory, asked->relation, verb ) )
         {
            if( isSameVerb( memory, asked->relation, verb ) ) /* it is about another time */
               continue;
            first[ count ]    = asked->relation;
            second[ count++ ] = verb;
         }
         if( !isSameObject( &known, asked->object, rule->item ) )
         {
            first[ count ]    = asked->object;
            second[ count++ ] = rule->item->object;
         }
         found = count > 0;
         for( int k = 0; k < count && found; ++k )
            found = isOpenPair( memory, first[ k ], second[ k ] );
         if( !found )
            continue;
         strcpy( name, nodes[ i ].name );
         *word  = IIF( first[ 0 ] == nodes[ i ].name, name, first[ 0 ] );
         *other = second[ 0 ];
      }
   freePremises( &known );

   return found;
}

/* It is asked whether two forms are the same word. After yes the sentence is answered again. */
static void askPair( Text *to, const Sentence *about, const char *word, const char *other )
{
   putText( to, "\n\n" );
   putText( to, say( SAY_SAME ) );
   putText( to, word );
   putText( to, say( SAY_SAME_AND ) );
   putText( to, other );
   putText( to, say( SAY_SAME_END ) );

   dropPending();
   unsettled          = makeSentence( word, ADG_SAME, other );
   waiting            = copySentence( about );
   waiting.form       = IIF( about->form == FORM_STATEMENT, FORM_QUESTION, about->form );
   waiting.savedUntil = about->savedUntil;

   /* "Ala już nie lubi kawy" will settle "Ala lubi kawę" as soon as both are the same. */
   waiting.changed = about->changed && about->form == FORM_STATEMENT && about->source == NULL;
}

/* When something is known that differs only in the form of one word, it is asked about this word. */
static xBool askSame( Text *to, const AdgMemory *memory, const Sentence *about )
{
   const char *word;
   const char *other;

   if( adg_similar( memory, about->subject, about->relation, about->object, &word, &other ) == NULL &&
       ( about->form != FORM_ABOUT || adg_similar( memory, NULL, NULL, about->subject, &word, &other ) == NULL ) &&
       !findForms( memory, about, &word, &other ) )
      return F;
   askPair( to, about, word, other );

   return T;
}

/* A password is shown only when it was asked about. */
static xBool isHidden( const AdgMemory *memory, const AdgExperience *item, xBool wanted )
{
   return !wanted && ( adg_secret( memory, item->subject ) || adg_secret( memory, item->object ) );
}

/* The statements closest to a question without an answer: first those with two of its parts,
 * and when there is none, those with one.
 */
static xBool putNearest( Text *to, const AdgMemory *memory, const Sentence *asked )
{
   const char *tries[][ 3 ] = { { asked->subject, NULL, asked->object },
                                { asked->subject, asked->relation, NULL },
                                { NULL, asked->relation, asked->object },
                                { asked->subject, NULL, NULL },
                                { NULL, NULL, asked->object } };
   const xBool full         = asked->subject != NULL && asked->object != NULL;
   const xBool wanted       = ( asked->subject != NULL && adg_secret( memory, asked->subject ) ) ||
                        ( asked->object != NULL && adg_secret( memory, asked->object ) );
   const Sentence now       = NO_SENTENCE;
   uint64_t    put[ EXAMPLES ];
   int         count        = 0;

   for( int i = IIF( full, 0, 3 ); i < IIF( full && count > 0, 3, 5 ); ++i )
   {
      size_t        found;
      AdgStatement *all;

      /* Almost everything is about the user, so this alone brings nothing closer. */
      if( IIF( tries[ i ][ 0 ] == NULL, tries[ i ][ 2 ] == NULL || *tries[ i ][ 2 ] == 0,
               isMyself( tries[ i ][ 0 ] ) && tries[ i ][ 1 ] == NULL && tries[ i ][ 2 ] == NULL ) )
         continue;
      all = adg_answers( memory, INT64_MAX, tries[ i ][ 0 ], tries[ i ][ 1 ], tries[ i ][ 2 ], &found );
      if( all == NULL )
         exit( 1 );
      for( size_t j = 0; j < found && count < EXAMPLES; ++j )
      {
         xBool again = isHidden( memory, all[ j ].first, wanted );

         for( int k = 0; k < count; ++k )
            again = again || put[ k ] == all[ j ].first->id;
         if( again )
            continue;
         if( count == 0 )
         {
            putText( to, "\n\n" );
            putText( to, say( SAY_NEAREST ) );
         }
         putShort( to, memory, &all[ j ], &now );
         put[ count++ ] = all[ j ].first->id;
      }
      free( all );
   }

   return count > 0;
}

/* Words that are found in too many sentences to tell them apart. */
static xBool isCommon( const Word *word )
{
   return word->text[ 1 ] == 0 || adg_compare_text( word->text, MYSELF ) == 0 || isOf( word, closedWords ) ||
          isOf( word, beWords ) || isOf( word, haveWords ) || isOf( word, pronounWords ) || isOf( word, whoWords ) ||
          isOf( word, whatWords ) || isOf( word, whenWords ) || isOf( word, otherWords ) || isTimeWord( word ) ||
          isOf( word, guessWords );
}

/* The statements that share words with the text, as "co było z lekarzem?" does with "idę do lekarza".
 * Those with the part except, which were shown before, are left out; it can be NULL. It is only a
 * guess at what was meant, so no use is noted. F is returned when no statement was put.
 */
static xBool putFound( Text *to, const AdgMemory *memory, const char *text, const char *except, Saying title )
{
   char         *copy   = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   const xBool   wanted = adg_secret( memory, text );
   const Sentence now   = NO_SENTENCE;
   size_t        count  = 0;
   size_t        put    = 0;
   size_t        known  = 0;
   size_t        hidden = 0;
   Word          words[ WORDS ];
   const char   *cues[ WORDS ];
   int           number;
   AdgStatement *all;

   for( char *c = strpbrk( copy, ".,;:!?\"()" ); c != NULL; c = strpbrk( c, ".,;:!?\"()" ) )
      *c = ' ';
   number = cutWords( copy, words );

   /* The verbs are looked for only when there is nothing else: Z kim mieszkam? */
   for( int verbs = 0; verbs < 2 && count == 0; ++verbs )
      for( int i = 0; i < number; ++i )
         if( !isCommon( &words[ i ] ) && isOf( &words[ i ], verbWords ) == ( verbs == 1 ) )
            cues[ count++ ] = words[ i ].text;

   all = adg_search( memory, cues, count, &count );
   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgExperience *first = all[ i ].first;

      if( except != NULL &&
          ( adg_same( memory, first->subject, except ) || adg_same( memory, first->object, except ) ) )
      {
         ++known;
         continue;
      }
      if( isHidden( memory, first, wanted ) )
      {
         ++hidden;
         continue;
      }
      if( put == EXAMPLES )
         continue;
      if( put++ == 0 )
      {
         putText( to, "\n\n" );
         putText( to, say( title ) );
      }
      putShort( to, memory, &all[ i ], &now );
   }
   if( count - known - hidden > EXAMPLES )
   {
      putText( to, "\n" );
      putFormat( to, say( SAY_MORE_FOUND ), count - known - hidden );
   }
   if( hidden > 0 )
   {
      putText( to, IIF( put > 0, "\n", "\n\n" ) );
      putFormat( to, say( SAY_HIDDEN ), hidden );
   }
   free( all );
   free( copy );

   return put > 0;
}

/* The answer to a question for which only similar words are known. When there are none, F is returned,
 * and then something can be added to the answer with the text note.
 */
static xBool putGuess( Text *to, Text *note, const AdgMemory *memory, const char *text, WebMark *mark )
{
   Text        found = { NULL, 0, 0 };
   const xBool some  = putFound( &found, memory, text, NULL, SAY_PERHAPS );

   if( some )
   {
      putText( to, say( SAY_NOT_SURE ) );
      *mark = WEB_MARK_GUESS;
   }
   if( found.data != NULL )
      put( IIF( some, to, note ), found.data, found.length );
   free( found.data );

   return some;
}

static xBool isStranger( const AdgMemory *memory, const char *part )
{
   return part != NULL && *part != 0 && adg_compare_text( part, MYSELF ) != 0 &&
          adg_find( memory, NULL, part, NULL, NULL ) == NULL && adg_find( memory, NULL, NULL, NULL, part ) == NULL;
}

/* The user can give the part that was asked for with the next message. In a short answer it is not mentioned. */
static void offerMissing( Text *answer, const Sentence *asked )
{
   putText( answer, IIF( brief, "", "\n\n" ) );
   putText( answer, IIF( brief, "", say( IIF( asked->form == FORM_WHEN, SAY_WHEN_MISSING, SAY_MISSING ) ) ) );
   missing          = copySentence( asked );
   missing.positive = asked->positive;
   missing.form     = asked->form;
}

/* A question without an answer. Something can follow from the memory, or a word can have another
 * form, or only the closest things are shown. Then the user can give the answer at once.
 */
static void putUnknown( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const xBool full  = asked->subject != NULL && asked->object != NULL;
   const xBool past  = asked->savedUntil != INT64_MAX;
   Text        more  = { NULL, 0, 0 };
   Text        words = { NULL, 0, 0 };
   Premises    premises;
   Conclusion  found[ EXAMPLES ];
   Conclusion  doubtful;
   int         count;
   xBool       known;
   xBool       offer = !past && !( full && !asked->positive ); /* "tak" to "czy Ala nie lubi kawy?" is not clear */
   xBool       which;

   readPremises( &premises, memory, asked->savedUntil );
   count = conclude( &premises, asked, T, found, &doubtful );
   known = count > 0;
   putConclusions( answer, memory, &premises, asked, found, count, mark );
   which = !known && !past && askWhich( answer, memory, asked, &doubtful );
   freePremises( &premises );
   if( which )
      return;

   putText( &words, IIF( asked->subject != NULL, asked->subject, "" ) );
   putText( &words, " " );
   putText( &words, IIF( asked->object != NULL, asked->object, "" ) );

   if( known )
      offer = offer && full;
   else if( !past && askSame( &more, memory, asked ) )
      offer = F;
   else if( !past && !brief && !putNearest( &more, memory, asked ) )
      putFound( &more, memory, words.data, NULL, SAY_PERHAPS );

   if( !known )
   {
      putNotKnown( answer, asked );
      if( offer && !brief && ( isStranger( memory, asked->subject ) || isStranger( memory, asked->object ) ) )
      {
         putText( answer, "\n" );
         putText( answer, say( SAY_NO_RECORD ) );
         putText( answer, IIF( isStranger( memory, asked->subject ), asked->subject, asked->object ) );
         putText( answer, "." );
      }
      if( more.data != NULL )
         put( answer, more.data, more.length );
   }
   free( more.data );
   free( words.data );
   if( !offer )
      return;

   if( full && asked->form == FORM_QUESTION )
   {
      putText( answer, IIF( brief, "", "\n\n" ) );
      putText( answer, IIF( brief, "", say( SAY_IF_KNOWN ) ) );
      unsettled      = copySentence( asked );
      unsettled.wait = WAIT_OFFER;
   }
   else
      offerMissing( answer, asked );
}

/* ---------------------------------------------------------------------------------------------
   Questions of the program
   --------------------------------------------------------------------------------------------- */

/* What was true only before today, or what has happened once. */
static xBool isGone( const Sentence *one )
{
   int64_t first;
   int64_t last;

   spanOf( one, &first, &last );

   return last < todayOf() || ( *one->from != 0 && strcmp( one->from, one->until ) == 0 );
}

/* The latest confirmed statement that is usually not true together with the given one. Its first
 * experience is NULL when there is none. Both have to be true now.
 */
static AdgStatement findRival( const AdgMemory *memory, const Sentence *one )
{
   size_t        count;
   AdgStatement *all   = adg_answers( memory, INT64_MAX, one->subject, one->relation, NULL, &count );
   AdgStatement  rival = { 0 };

   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count && rival.first == NULL && !isGone( one ) && !comesBack( one->object ); ++i )
      if( all[ i ].fact.answer == ADG_YES && all[ i ].fact.certainty > 0 && !all[ i ].fact.ended &&
          !adg_is_event( all[ i ].first ) && !comesBack( all[ i ].first->object ) &&
          !adg_same( memory, all[ i ].first->object, one->object ) &&
          excludes( one->subject, one->relation, all[ i ].first->object, one->object ) )
         rival = all[ i ];
   free( all );

   return rival;
}

/* A statement that may not be true any more is asked about. When the answer is no, it is not true from the
 * given time on, or from today when the time is empty.
 */
static void askStill( Text *to, const AdgMemory *memory, const AdgStatement *one, const char *since )
{
   const Sentence now = NO_SENTENCE;

   unsettled = sentenceOf( latestOf( memory, one, &now ) );
   cutText( unsettled.since, sizeof( unsettled.since ), since, strlen( since ) );
   putText( to, "\n\n" );
   putText( to, say( SAY_EARLIER ) );
   putAsking( to, &unsettled, SAY_STILL, NULL );
}

/* "Ala mieszka w Gdańsku" is said after "Ala mieszka w Krakowie". Nothing is settled by the program:
 * it is asked whether the earlier one is still true.
 */
static xBool askEarlier( Text *to, const AdgMemory *memory, const Sentence *one )
{
   const AdgStatement rival = findRival( memory, one );

   if( rival.first != NULL )
      askStill( to, memory, &rival, one->from );

   return rival.first != NULL;
}

/* "Ala mieszkała w Krakowie do 2024" is said after "Ala mieszka w Krakowie". */
static xBool askPresent( Text *to, const AdgMemory *memory, const Sentence *one )
{
   size_t        count;
   int64_t       first;
   int64_t       last;
   char          since[ ADG_DAY_BYTES ];
   xBool         found = F;
   AdgStatement *all;

   spanOf( one, &first, &last );
   if( !one->positive || *one->until == 0 || strcmp( one->from, one->until ) == 0 || last >= todayOf() )
      return F;
   all = adg_answers( memory, INT64_MAX, one->subject, NULL, one->object, &count );
   if( all == NULL )
      exit( 1 );

   /* After 2024 comes 2025, and after 2024-05 comes 2024-06. */
   adg_day_text( last + 1, since );
   if( strlen( one->until ) < strlen( "2024-W" ) + 2 )
      since[ strlen( one->until ) ] = 0;
   for( size_t i = 0; i < count && !found; ++i )
      if( all[ i ].fact.answer == ADG_YES && all[ i ].fact.certainty > 0 && !all[ i ].fact.ended &&
          !adg_is_event( all[ i ].first ) && !isPast( all[ i ].first->relation ) &&
          isSameVerb( memory, one->relation, all[ i ].first->relation ) )
      {
         askStill( to, memory, &all[ i ], since );
         found = T;
      }
   free( all );

   return found;
}

/* "Ala lubi kawę" and "Ala nie lubi kawy" contradict each other, when it is the same word. */
static xBool isDoubtful( const AdgMemory *memory, const AdgStatement *one )
{
   const char          *word;
   const char          *other;
   const AdgExperience *item = adg_similar( memory, one->first->subject, one->first->relation, one->first->object,
                                            &word, &other );

   return item != NULL && !adg_is_event( item ) && !adg_is_event( one->first ) &&
          adg_ask( memory, item->subject, item->relation, item->object ).answer != one->fact.answer;
}

/* After "kto lubi kawę?" it is asked about "kawy" when somebody likes "kawy". Those who do not like it
 * do not matter.
 */
static xBool askOthers( Text *answer, const AdgMemory *memory, const Sentence *asked )
{
   const AdgExperience *item = NULL;

   if( asked->subject != NULL || asked->object == NULL )
      return F;
   while( ( item = adg_find( memory, item, NULL, asked->relation, NULL ) ) != NULL )
      if( adg_alike( asked->object, item->object ) && !adg_same( memory, asked->object, item->object ) &&
          adg_find( memory, NULL, asked->object, ADG_SAME, item->object ) == NULL &&
          ( adg_ask( memory, item->subject, item->relation, item->object ).answer == ADG_NO ) != asked->positive )
      {
         askPair( answer, asked, asked->object, item->object );
         return T;
      }

   return F;
}

/* After an answer a contradiction is asked about, and so is an earlier place or name. Otherwise a
 * single answer is kept, and it can be confirmed or corrected by the next message.
 */
static void askFurther( Text *answer, const AdgMemory *memory, const Sentence *asked, const Answers *found,
                        WebMark *mark )
{
   const AdgStatement  *all   = found->all;
   const size_t         count = found->count;
   const xBool          full  = asked->subject != NULL && asked->object != NULL;
   Sentence             one   = questionOf( memory, &all[ 0 ], asked );
   AdgStatement         rival = { 0 };

   if( !isTimed( asked ) && !all[ 0 ].fact.ended )
      rival = findRival( memory, &one );

   if( count == 1 && all[ 0 ].fact.answer == ADG_CONFLICT )
   {
      putText( answer, "\n\n" );
      putAsking( answer, &one, SAY_TRUE, NULL );
      unsettled = one;
   }
   else if( count == 1 && isDoubtful( memory, &all[ 0 ] ) && askSame( answer, memory, &one ) )
   {
      sentenceFree( &one );
      *mark = WEB_MARK_GUESS;
   }
   else if( full && all[ 0 ].fact.answer == ADG_YES && rival.first != NULL && rival.fact.certainty < 100 &&
            rival.saved > all[ 0 ].saved )
   {
      putText( answer, "\n\n" );
      putText( answer, say( SAY_NEWER ) );
      putStated( answer, memory, latestOf( memory, &rival, asked ), T, F );
      putText( answer, ".\n" );
      putAsking( answer, &one, SAY_STILL, NULL );
      unsettled = one;
      *mark     = WEB_MARK_GUESS;
   }
   else if( !full && all[ 0 ].fact.answer == ADG_YES && all[ 0 ].fact.certainty < 100 && rival.first != NULL &&
            askEarlier( answer, memory, &one ) )
      sentenceFree( &one );
   else if( askOthers( answer, memory, asked ) )
      sentenceFree( &one );
   else if( count == 1 )
   {
      one.positive = all[ 0 ].fact.answer == ADG_YES;
      shown        = one;
   }
   else
      sentenceFree( &one );
}

/* T is returned for an open matter of the user. "Muszę oddać raport do piątku" is open also after Friday. */
static xBool isOpen( const AdgMemory *memory, const AdgStatement *one, const char *subject )
{
   const xBool mine = isMyself( subject ) && among( one->first->subject, ownNames );

   return one->fact.answer == ADG_YES && isDuty( memory, one->first ) &&
          ( mine || adg_same( memory, subject, one->first->subject ) );
}

/* T is returned for a sentence that says what someone has to do. */
static xBool isMatter( const AdgMemory *memory, const Sentence *one )
{
   const AdgExperience key = keyOf( one );

   return one->positive && one->relation != NULL && one->object != NULL && isDuty( memory, &key );
}

/* The last day for an open matter of the user, or INT64_MAX when there is none. */
static int64_t lastDayOf( const AdgMemory *memory, const AdgStatement *one )
{
   const Sentence       now  = NO_SENTENCE;
   const AdgExperience *item = NULL;

   if( isOpen( memory, one, MYSELF ) )
      item = latestOf( memory, one, &now );

   return IIF( item != NULL && *item->until != 0, item->ends, INT64_MAX );
}

/* A question about the statement of an experience, with the reason for asking. What the memory says
 * is not shown before the reply, so that the reply does not depend on it. Only in a contradiction
 * both sides are needed.
 */
static void putQuestion( Text *to, const AdgMemory *memory, const AdgExperience *item, Saying title, xBool drawn,
                         WebMark *mark )
{
   const Sentence      now    = NO_SENTENCE;
   const AdgStatement  one    = adg_statement( memory, INT64_MAX, item );
   const AdgFact       fact   = one.fact;
   const size_t        count  = fact.confirmed + fact.denied;
   Text                reason = { NULL, 0, 0 };
   Saying              asking = IIF( fact.answer == ADG_YES && fact.certainty > 0 && !isPast( item->relation ),
                                     SAY_STILL, SAY_TRUE );
   Saying              why    = IIF( count == 1, SAY_WHY_ONE, SAY_WHY_LEAST );

   if( drawn )
      why = SAY_WHY_DRAWN;
   else if( fact.answer == ADG_CONFLICT )
      why = SAY_WHY_CONFLICT;
   else if( fact.planned || lastDayOf( memory, &one ) < todayOf() )
      why = SAY_WHY_PLAN;
   else if( fact.reported )
      why = SAY_WHY_OTHERS;
   else if( fact.assumed )
      why = SAY_WHY_ASSUMED;
   if( lastDayOf( memory, &one ) < todayOf() || ( fact.planned && isDuty( memory, item ) ) )
      asking = SAY_IS_DONE;
   else if( fact.planned )
      asking = SAY_HAPPENED;
   if( why == SAY_WHY_LEAST )
      putFormat( &reason, say( why ), count );
   else
      putText( &reason, say( why ) );

   dropPending();
   unsettled      = questionOf( memory, &one, &now );
   unsettled.done = asking == SAY_IS_DONE;
   questionId     = item->id;
   *mark          = WEB_MARK_NONE;
   putText( to, say( title ) );
   putAsking( to, &unsettled, asking, reason.data );
   if( fact.answer == ADG_CONFLICT )
   {
      putText( to, "\n\n" );
      putFact( to, memory, &one, &now, mark );
   }
   free( reason.data );
}

/* The number of the saved record is returned, or 0 when it is not saved. The chat is noted in it. */
static uint64_t keep( AdgMemory *memory, AdgKind kind, const Sentence *sentence, const char *object, xBool positive )
{
   const AdgDetails details = { sentence->from, sentence->until, sentence->with, current };

   if( *current == 0 )
      newId();
   if( sentence->slip != 0 )
      return IIF( adg_correct_details( memory, sentence->slip, positive, sentence->subject, sentence->relation, object,
                                       &details ),
                  sentence->slip, 0 );

   return adg_remember_details( memory, kind, positive, ( int64_t )time( NULL ),
                                IIF( sentence->source != NULL, sentence->source, ADG_USER ), sentence->subject,
                                sentence->relation, object, &details );
}

/* How often the memory was right, counted from what was settled by the user. */
static void putTracks( Text *to, const AdgMemory *memory )
{
   static const Saying names[ ADG_TRACKS ] = { SAY_TRACK_ONE, SAY_TRACK_TWO, SAY_TRACK_MORE, SAY_TRACK_SETTLED,
                                               SAY_TRACK_OTHERS };
   AdgTrack            tracks[ ADG_TRACKS ];
   xBool               begun = F;

   if( !adg_track( memory, tracks ) )
      exit( 1 );

   for( int i = 0; i < ADG_TRACKS; ++i )
   {
      const AdgTrack *one = &tracks[ ( i + 1 ) % ADG_TRACKS ];

      if( one->checked == 0 )
         continue;
      if( !begun )
      {
         putText( to, "\n\n" );
         putText( to, say( SAY_TRACK ) );
      }
      begun = T;
      putText( to, "\n• " );
      putText( to, say( names[ i ] ) );
      putFormat( to, say( SAY_TRACK_COUNT ), one->right, one->checked );
   }
}

/* The answer to a request for what is known: every statement once, the most
 * important first. The frame is green only when all of them are confirmed. The number of
 * the records is told only when it is not the same as the number of the confirmations. No use
 * is noted, because the statements are only looked through.
 */
static xBool listStatements( Text *answer, WebMark *mark )
{
   const Sentence now    = NO_SENTENCE;
   AdgMemory     *memory = openMemory( answer );
   AdgStatement  *all;
   size_t         count;

   if( memory == NULL )
      return F;

   all = adg_statements( memory, ( int64_t )time( NULL ), &count );
   if( all == NULL )
      exit( 1 );

   dropPending();
   if( count == 0 )
      putText( answer, say( SAY_NOTHING ) );
   else
      putFormat( answer, say( SAY_STATEMENTS ), count );

   for( size_t i = 0; i < count; ++i )
   {
      const AdgStatement *one    = &all[ i ];
      const uint64_t      tenths = ( uint64_t )( one->strength * 10 + 0.5 );

      putText( answer, "\n• " );
      putAnswer( answer, memory, &one->fact, latestOf( memory, one, &now ), &now );
      putFormat( answer, say( SAY_STRENGTH ), tenths / 10, tenths % 10 );
      if( !isCounted( &one->fact ) || one->outdated > 0 || one->count != one->fact.confirmed + one->fact.denied )
      {
         putText( answer, " " );
         putFormat( answer, say( SAY_RECORDS ), one->count );
      }
      if( one->outdated > 0 )
         putFormat( answer, say( SAY_OUTDATED ), one->outdated );
      putUses( answer, one->recalled );
      *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, markOf( &one->fact ) );
   }
   free( all );
   putTracks( answer, memory );
   adg_close( memory );

   return T;
}

/* ---------------------------------------------------------------------------------------------
   Habits
   --------------------------------------------------------------------------------------------- */

/* A habit is one matter on the same day of the week, more often than it would be by chance, see adg_is_habit. The
 * habits are counted anew from the days of the last half a year whenever they are asked about, and none of them is
 * saved before the user has confirmed it. A day without a record says nothing, so only a day of which it was said that
 * it was not so counts against a habit.
 */
#define HABIT_WEEKS   26
#define HABIT_PAUSE   5    /* one that was not met for more weeks is told apart from the others */
#define HABIT_DEEDS   2000 /* so many days at most are compared, the latest ones */
#define HABIT_RECORDS 6    /* so many numbers of the records are shown */

/* What was done on one day, or was not done. */
typedef struct
{
   const AdgExperience *item;
   xBool                done;
   xBool                tried; /* the same matter was looked at already */
   Matter               matter;
} Deed;

/* What is seen in the records. The words are those of the item, and the matter takes so many bytes of its object. */
typedef struct
{
   const AdgExperience *item;
   size_t               size;
   Matter               matter;
   int                  weekday;
   size_t               hits;
   size_t               all;
   int64_t              last;
   uint64_t             ids[ HABIT_RECORDS ]; /* the latest first */
   int                  records;
} Habit;

/* What the user has said about the times that come back, and what is seen. All of it is valid until the memory is
 * changed.
 */
typedef struct
{
   AdgStatement *told;
   size_t        toldCount;
   Deed         *deeds;
   size_t        deedCount;
   Habit        *seen;
   size_t        seenCount;
   Habit         nearest; /* the best one of those that are not enough; it has no hits when there is none */
} Habits;

/* "Boli mnie głowa" is about the user too. */
static xBool isMine( const AdgExperience *item )
{
   return among( item->subject, ownNames ) || among( item->object, meWords );
}

/* T is returned when it is known for sure that something has happened on one day not long ago, or that it has not.
 * What has to be done is not a habit.
 */
static xBool isDeed( const AdgMemory *memory, const AdgStatement *one )
{
   const AdgExperience *item  = one->first;
   const AdgFact       *fact  = &one->fact;
   const int64_t        today = todayOf();

   return adg_is_event( item ) && item->begins == item->ends && item->begins <= today &&
          item->begins > today - 7 * HABIT_WEEKS && ( fact->answer == ADG_YES || fact->answer == ADG_NO ) &&
          !fact->planned && !fact->assumed && !fact->reported && !isDuty( memory, item );
}

/* T is returned when the user has said that it is so again and again. */
static xBool isTold( const AdgStatement *one )
{
   return !adg_is_event( one->first ) && !one->fact.ended && !isPast( one->first->relation ) &&
          ( among( one->first->relation, habitWords ) || comesBack( one->first->object ) );
}

/* "Ja mam nawyk w piątki: byłam na basenie" is about being there. */
static Matter matterOfTold( const AdgExperience *item )
{
   const char *said = strstr( item->object, ": " );
   char        relation[ 80 ];
   size_t      size;

   if( said == NULL || !among( item->relation, habitWords ) )
      return matterAbout( item->subject, item->relation, item->object );
   said += strlen( ": " );
   size  = strcspn( said, " " );
   if( strncmp( said + size, " się", strlen( " się" ) ) == 0 )
      size += strlen( " się" );
   cutText( relation, sizeof( relation ), said, size );

   return matterAbout( item->subject, relation, said + size );
}

static int compareDeeds( const void *a, const void *b )
{
   const AdgExperience *one   = ( ( const Deed * )a )->item;
   const AdgExperience *other = ( ( const Deed * )b )->item;

   if( one->begins != other->begins )
      return IIF( one->begins < other->begins, -1, 1 );

   return IIF( one->id < other->id, -1, one->id > other->id );
}

/* On how many days of every day of the week it was so, and on how many it was said that it was not. Several records
 * of one day count once.
 */
static void countDays( const Habits *in, const Matter *matter, xBool asked, size_t done[ 7 ], size_t missed[ 7 ],
                       int64_t *last )
{
   memset( done, 0, 7 * sizeof( *done ) );
   memset( missed, 0, 7 * sizeof( *missed ) );
   *last = INT64_MIN;
   for( size_t i = 0; i < in->deedCount; )
   {
      const int64_t day = in->deeds[ i ].item->begins;
      xBool         yes = F;
      xBool         no  = F;

      for( ; i < in->deedCount && in->deeds[ i ].item->begins == day; ++i )
         if( IIF( asked, isAbout( matter, &in->deeds[ i ].matter ), isSameMatter( matter, &in->deeds[ i ].matter ) ) )
         {
            yes = yes || in->deeds[ i ].done;
            no  = no || !in->deeds[ i ].done;
         }
      done[ weekdayOf( day ) ]   += yes;
      missed[ weekdayOf( day ) ] += no && !yes;
      *last = IIF( yes, day, *last );
   }
}

static xBool isHit( const Habit *one, const Deed *deed )
{
   return deed->done && weekdayOf( deed->item->begins ) == one->weekday && isSameMatter( &one->matter, &deed->matter );
}

/* The object of a habit without the words that do not belong to the matter: na basenie. */
static const char *objectOf( const Habit *one, char object[ 256 ] )
{
   cutText( object, 256, one->item->object, one->size );

   return object;
}

/* The words of the record that has the fewest of them are shown, when the others have them all too. Otherwise only the
 * first word that matters is left, as of "zupę pomidorową" and "zupę ogórkową".
 */
static void describe( Habit *to, const Habits *in )
{
   const Deed *best = NULL;
   xBool       all  = T;
   char        object[ 256 ];

   for( size_t i = in->deedCount; i-- > 0; )
   {
      const Deed *one = &in->deeds[ i ];

      if( !isHit( to, one ) )
         continue;
      if( best == NULL )
         to->last = one->item->begins;
      if( to->records < HABIT_RECORDS )
         to->ids[ to->records++ ] = one->item->id;
      if( best == NULL || one->matter.count < best->matter.count )
         best = one;
   }
   for( size_t i = 0; i < in->deedCount; ++i )
      all = all && ( !isHit( to, &in->deeds[ i ] ) || holds( &in->deeds[ i ].matter, &best->matter ) );
   to->item   = best->item;
   to->size   = IIF( all, best->matter.end, best->matter.first );
   to->matter = matterAbout( to->item->subject, to->item->relation, objectOf( to, object ) );
}

/* One matter is looked at: on which days of the week it falls more often than by chance. */
static void lookAt( Habits *in, const Matter *matter )
{
   size_t  done[ 7 ];
   size_t  missed[ 7 ];
   size_t  all = 0;
   int64_t last;

   countDays( in, matter, F, done, missed, &last );
   for( int i = 0; i < 7; ++i )
      all += done[ i ];
   for( int i = 0; i < 7; ++i )
   {
      Habit one   = { .matter = *matter, .weekday = i, .hits = done[ i ], .all = all + missed[ i ] };
      xBool again = one.hits < 2;

      for( size_t j = 0; j < in->seenCount && !again; ++j )
         again = in->seen[ j ].weekday == i && isSameMatter( &in->seen[ j ].matter, matter );
      if( again )
         continue;
      describe( &one, in );
      if( adg_is_habit( one.hits, one.all ) )
      {
         in->seen = grow( in->seen, ( in->seenCount + 1 ) * sizeof( Habit ) );
         in->seen[ in->seenCount++ ] = one;
      }
      else if( one.hits > in->nearest.hits || ( one.hits == in->nearest.hits && one.all < in->nearest.all ) )
         in->nearest = one;
   }
}

/* The habits of the subject are found among the given statements. The matters with the fewest words come first, because
 * they stand also for those with more of them. What the user has said about the same matter and day is kept instead of
 * what is seen.
 */
static Habits findHabits( const AdgMemory *memory, const char *subject, const AdgStatement *all, size_t count )
{
   const xBool mine  = isMyself( subject );
   Habits      found = { 0 };
   size_t      first = 0;

   found.told  = grow( NULL, ( count + 1 ) * sizeof( AdgStatement ) );
   found.deeds = grow( NULL, ( count + 1 ) * sizeof( Deed ) );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgExperience *item = all[ i ].first;
      Manner               ignored;

      if( ( mine && !isMine( item ) ) || isHidden( memory, item, F ) ||
          readManner( item->relation, item->object, &ignored ) )
         continue;
      if( isTold( &all[ i ] ) )
         found.told[ found.toldCount++ ] = all[ i ];
      else if( isDeed( memory, &all[ i ] ) )
         found.deeds[ found.deedCount++ ] = ( Deed ){ .item = item, .done = all[ i ].fact.answer == ADG_YES };
   }
   qsort( found.deeds, found.deedCount, sizeof( Deed ), compareDeeds );
   if( found.deedCount > HABIT_DEEDS )
   {
      first           = found.deedCount - HABIT_DEEDS;
      found.deedCount = HABIT_DEEDS;
      memmove( found.deeds, found.deeds + first, HABIT_DEEDS * sizeof( Deed ) );
   }
   for( size_t i = 0; i < found.deedCount; ++i )
   {
      const AdgExperience *item = found.deeds[ i ].item;

      found.deeds[ i ].matter = matterAbout( item->subject, item->relation, item->object );
   }

   for( int words = 0; words <= MATTER_WORDS; ++words )
      for( size_t i = found.deedCount; i-- > 0; )
      {
         const Matter *matter = &found.deeds[ i ].matter;

         if( !found.deeds[ i ].done || found.deeds[ i ].tried || matter->count != words )
            continue;
         for( size_t j = 0; j <= i; ++j )
            found.deeds[ j ].tried = found.deeds[ j ].tried ||
                                     ( strcmp( matter->verb, found.deeds[ j ].matter.verb ) == 0 &&
                                       matter->count == found.deeds[ j ].matter.count &&
                                       holds( matter, &found.deeds[ j ].matter ) );
         lookAt( &found, matter );
      }

   for( size_t i = 0; i < found.seenCount; )
   {
      xBool same = F;

      for( size_t j = 0; j < found.toldCount && !same; ++j )
      {
         const Matter matter = matterOfTold( found.told[ j ].first );
         xBool        ignored;

         same = ( daysOf( found.told[ j ].first->object, &ignored ) >> found.seen[ i ].weekday & 1 ) &&
                isSameMatter( &matter, &found.seen[ i ].matter );
      }
      if( same )
      {
         --found.seenCount;
         memmove( found.seen + i, found.seen + i + 1, ( found.seenCount - i ) * sizeof( Habit ) );
      }
      else
         ++i;
   }

   return found;
}

static Habits habitsOf( const AdgMemory *memory, const char *subject )
{
   size_t        count;
   AdgStatement *all = adg_answers( memory, INT64_MAX, IIF( isMyself( subject ), NULL, subject ), NULL, NULL, &count );
   Habits        found;

   if( all == NULL )
      exit( 1 );
   found = findHabits( memory, subject, all, count );
   free( all );

   return found;
}

static void freeHabits( Habits *all )
{
   free( all->told );
   free( all->deeds );
   free( all->seen );
}

/* "Nie mam nawyku" is an answer to what was only seen, so the habit is not mentioned any more. */
static xBool isRefused( const AdgStatement *told )
{
   return told->fact.answer == ADG_NO && among( told->first->relation, habitWords );
}

/* T is returned for what was seen not long ago. */
static xBool isCurrent( const Habit *one )
{
   return one->last >= todayOf() - 7 * HABIT_PAUSE;
}

/* The habit is kept in this form when the user has confirmed or denied it: Ja | mam nawyk | w piątki: byłam na
 * basenie.
 */
static Sentence habitSentence( const Habit *one )
{
   const xBool many = strcmp( one->item->subject, OURSELVES ) == 0 || strcmp( one->item->subject, "We" ) == 0;
   char        days[ REPEAT_BYTES ];
   char        object[ 256 ];
   Text        said = { NULL, 0, 0 };
   Sentence    sentence;

   writeDays( 1 << one->weekday, language == 0, days );
   putText( &said, days );
   putText( &said, ": " );
   putText( &said, one->item->relation );
   putText( &said, IIF( one->size > 0, " ", "" ) );
   putText( &said, objectOf( one, object ) );
   sentence = makeSentence( one->item->subject, habitWords[ IIF( language == 0, 2, ( int )many ) ], said.data );
   free( said.data );

   return sentence;
}

/* W piątki: Ja byłam na basenie. 3 z 3 razy, ostatnio 18 grudnia 2026 (nr 3, 7, 12) */
static void putHabit( Text *to, const Habit *one, xBool named )
{
   AdgExperience said = *one->item;
   char          days[ REPEAT_BYTES ];
   char          object[ 256 ];
   char          last[ ADG_DAY_BYTES ];

   writeDays( 1 << one->weekday, language == 0, days );
   said.object = ( char * )objectOf( one, object );
   said.from   = "";
   said.until  = "";
   said.with   = "";
   if( named )
   {
      putText( to, days );
      putText( to, ": " );
   }
   putSentence( to, &said, T, F );
   putText( to, ". " );
   putFormat( to, say( SAY_HABIT_TIMES ), one->hits, one->all );
   putText( to, say( SAY_HABIT_LAST ) );
   adg_day_text( one->last, last );
   putDate( to, last, T );
   if( brief )
      return;
   putText( to, say( IIF( one->hits > HABIT_RECORDS, SAY_HABIT_LATEST, SAY_HABIT_NUMBERS ) ) );
   for( int i = one->records; i-- > 0; )
      putFormat( to, "%" PRIu64 "%s", one->ids[ i ], IIF( i > 0, ", ", ")" ) );
}

/* W ostatnim pół roku: 5 razy (piątki: 4, środy: 1), ostatnio 18 grudnia 2026. F is returned when it was not once. */
static xBool putCounts( Text *to, const Habits *in, const Matter *matter )
{
   size_t  done[ 7 ];
   size_t  missed[ 7 ];
   size_t  all = 0;
   size_t  put = 0;
   int64_t last;
   char    day[ REPEAT_BYTES ];

   countDays( in, matter, T, done, missed, &last );
   for( int i = 0; i < 7; ++i )
      all += done[ i ];
   if( all == 0 )
      return F;
   putText( to, say( SAY_HABIT_YEAR ) );
   putFormat( to, say( IIF( all == 1, SAY_ONCE, SAY_TIMES ) ), all );
   for( size_t most = all; most > 0; --most )
      for( int i = 0; i < 7; ++i )
         if( done[ i ] == most )
         {
            writeDays( 1 << i, language == 0, day );
            putText( to, IIF( put++ == 0, " (", ", " ) );
            putText( to, strchr( day, ' ' ) + 1 );
            putFormat( to, ": %zu", most );
         }
   putText( to, ")" );
   putText( to, say( SAY_HABIT_LAST ) );
   adg_day_text( last, day );
   putDate( to, day, T );
   putText( to, "." );

   return T;
}

/* T is returned when it is asked about this matter on these days. */
static xBool isAskedFor( const Sentence *asked, const Matter *matter, int days )
{
   Matter wanted;

   if( asked->days != 0 && ( asked->days & days ) == 0 )
      return F;
   if( asked->relation == NULL )
      return T;
   wanted = matterAbout( asked->subject, asked->relation, IIF( asked->object != NULL, asked->object, "" ) );

   return IIF( asked->object != NULL, isAbout( &wanted, matter ), strcmp( wanted.verb, matter->verb ) == 0 );
}

/* What the user has said, with the number of times it was so according to the records. In the list of habits there is
 * nothing that the user does not do, unless the records say something else.
 */
static size_t putTold( Text *to, AdgMemory *memory, const Habits *in, const Sentence *asked, const AdgStatement **only,
                       WebMark *mark )
{
   const Sentence now = NO_SENTENCE;
   size_t         put = 0;

   for( size_t i = 0; i < in->toldCount; ++i )
   {
      const AdgStatement *one    = &in->told[ i ];
      const Matter        matter = matterOfTold( one->first );
      size_t              done[ 7 ];
      size_t              missed[ 7 ];
      size_t              hits   = 0;
      size_t              all    = 0;
      int64_t             last;
      xBool               ignored;
      const int           days   = daysOf( one->first->object, &ignored );

      if( isRefused( one ) || !isAskedFor( asked, &matter, days ) )
         continue;
      countDays( in, &matter, F, done, missed, &last );
      for( int j = 0; j < 7; ++j )
      {
         const xBool fits = days >> j & 1;

         hits += IIF( fits, done[ j ], 0 );
         all  += done[ j ] + IIF( fits, missed[ j ], 0 );
      }
      if( one->fact.answer == ADG_NO && asked->object == NULL && !adg_is_habit( hits, all ) )
         continue;
      putShort( to, memory, one, &now );
      if( all > 0 && days != 0 && days != EVERY_DAY && asked->object == NULL && !brief )
         putFormat( to, say( SAY_HABIT_COUNTED ), hits, all );
      noteStatement( to, memory, INT64_MAX, one->first );
      *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, markOf( &one->fact ) );
      *only = one;
      ++put;
   }

   return put;
}

/* What is seen in the records, either not long ago or only before that. */
static size_t putSeen( Text *to, const Habits *in, const Sentence *asked, xBool current, const Habit **only )
{
   size_t put = 0;

   for( size_t i = 0; i < in->seenCount; ++i )
   {
      const Habit *one = &in->seen[ i ];

      if( isCurrent( one ) != current || !isAskedFor( asked, &one->matter, 1 << one->weekday ) )
         continue;
      if( put++ == 0 )
      {
         putText( to, IIF( to->length > 0, "\n\n", "" ) );
         putText( to, say( IIF( current, SAY_HABITS_SEEN, SAY_HABITS_OLD ) ) );
      }
      putText( to, "\n• " );
      putHabit( to, one, T );
      *only = one;
   }

   return put;
}

/* What happened on the given days of the week, the latest first, when nothing regular is seen there. */
static void putLatest( Text *to, const AdgMemory *memory, const Habits *in, const Sentence *asked )
{
   int put = 0;

   for( size_t i = in->deedCount; i-- > 0 && put < EXAMPLES; )
   {
      const Deed        *one  = &in->deeds[ i ];
      const AdgStatement said = adg_statement( memory, INT64_MAX, one->item );
      const Sentence     now  = NO_SENTENCE;

      if( !one->done || !isAskedFor( asked, &one->matter, 1 << weekdayOf( one->item->begins ) ) )
         continue;
      if( put++ == 0 )
      {
         putText( to, "\n" );
         putText( to, say( SAY_HABIT_BEFORE ) );
      }
      putShort( to, memory, &said, &now );
   }
}

/* What comes back on the same day of the week: what the user has said about it, and what is seen in the records. F is
 * returned when it was asked about one matter and nothing is known about it. When only one thing is put, it can be
 * confirmed or denied by the next message.
 */
static xBool putHabits( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const xBool         one    = asked->relation != NULL && asked->object != NULL;
   const size_t        before = answer->length;
   Habits              found  = habitsOf( memory, asked->subject );
   const AdgStatement *said   = NULL;
   const Habit        *only   = NULL;
   Text                lines  = { NULL, 0, 0 };
   Text                latest = { NULL, 0, 0 };
   Text                counts = { NULL, 0, 0 };
   size_t              told   = putTold( &lines, memory, &found, asked, &said, mark );
   size_t              seen;
   char                days[ REPEAT_BYTES ];

   if( told > 0 )
   {
      putText( answer, say( SAY_HABITS_TOLD ) );
      put( answer, lines.data, lines.length );
   }
   seen  = putSeen( answer, &found, asked, T, &only );
   seen += putSeen( answer, &found, asked, F, &only );
   *mark = IIF( seen > 0, WEB_MARK_GUESS, *mark );
   if( one && seen == 0 )
   {
      const Matter matter = matterAbout( asked->subject, asked->relation, asked->object );

      if( putCounts( &counts, &found, &matter ) )
      {
         putText( answer, IIF( told > 0, "\n\n", say( SAY_NO_HABIT_DAY ) ) );
         putText( answer, counts.data );
      }
   }
   if( told + seen == 0 && !one && ( asked->days != 0 || asked->relation != NULL ) )
   {
      writeDays( asked->days, language == 0, days );
      putLatest( &latest, memory, &found, asked );
      if( asked->days != 0 || latest.length > 0 )
      {
         putText( answer, say( SAY_NO_HABIT_THEN ) );
         putText( answer, IIF( asked->days != 0, " ", "" ) );
         putText( answer, IIF( asked->days != 0, days, "" ) );
         putText( answer, "." );
         put( answer, IIF( latest.length > 0, latest.data, "" ), latest.length );
      }
   }
   else if( told + seen == 0 && asked->relation == NULL )
   {
      putText( answer, say( SAY_NO_HABITS ) );
      putText( answer, say( SAY_HABIT_MEANS ) );
      if( found.nearest.hits > 0 )
      {
         putText( answer, "\n\n" );
         putText( answer, say( SAY_HABIT_NEAREST ) );
         putText( answer, "\n• " );
         putHabit( answer, &found.nearest, T );
      }
   }

   if( told == 1 && seen == 0 )
   {
      const Sentence now = NO_SENTENCE;

      shown          = sentenceOf( latestOf( memory, said, &now ) );
      shown.positive = said->fact.answer != ADG_NO;
   }
   else if( told == 0 && seen == 1 && among( only->item->subject, ownNames ) )
   {
      shown = habitSentence( only );
      if( !brief )
      {
         putText( answer, "\n\n" );
         putText( answer, say( SAY_HABIT_IF ) );
      }
   }
   free( lines.data );
   free( latest.data );
   free( counts.data );
   freeHabits( &found );

   return answer->length > before;
}

/* What is usual on this day of the week is added to what is known about the day, unless it is there already. */
static void putUsual( Text *answer, AdgMemory *memory, const char *subject, int64_t day, const Matter *listed,
                      size_t count, WebMark *mark )
{
   const Sentence now   = NO_SENTENCE;
   Habits         found = habitsOf( memory, subject );
   Text           lines = { NULL, 0, 0 };
   char           days[ REPEAT_BYTES ];

   for( size_t i = 0; i < found.toldCount + found.seenCount; ++i )
   {
      const AdgStatement *told  = IIF( i < found.toldCount, &found.told[ i ], NULL );
      const Habit        *seen  = IIF( told == NULL, &found.seen[ i - found.toldCount ], NULL );
      const Matter        one   = IIF( told != NULL, matterOfTold( told->first ), seen->matter );
      xBool               again;

      if( IIF( told != NULL, told->fact.answer != ADG_YES ||
                                ( daysOf( told->first->object, &again ) >> weekdayOf( day ) & 1 ) == 0,
               seen->weekday != weekdayOf( day ) || !isCurrent( seen ) ) )
         continue;
      again = F;
      for( size_t j = 0; j < count && !again; ++j )
         again = isSameMatter( &listed[ j ], &one );
      if( again )
         continue;
      if( told != NULL )
      {
         putShort( &lines, memory, told, &now );
         noteStatement( answer, memory, INT64_MAX, told->first );
         *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, markOf( &told->fact ) );
         continue;
      }
      putText( &lines, "\n• " );
      putHabit( &lines, seen, F );
      *mark = WEB_MARK_GUESS;
   }
   if( lines.length > 0 )
   {
      writeDays( 1 << weekdayOf( day ), language == 0, days );
      putText( answer, "\n\n" );
      putText( answer, say( SAY_USUALLY ) );
      putText( answer, days );
      putText( answer, ":" );
      put( answer, lines.data, lines.length );
   }
   free( lines.data );
   freeHabits( &found );
}

/* ---------------------------------------------------------------------------------------------
   The profile: everything that is known about the user
   --------------------------------------------------------------------------------------------- */

typedef enum
{
   PART_SELF,
   PART_LIKES,
   PART_AIMS,
   PART_HABITS,
   PART_PLANS,   /* and the open matters */
   PART_PEOPLE,  /* those who are close to the user */
   PART_MANNERS, /* how the program has to behave */
   PART_PAST,
   PARTS
} Part;

/* So many lines of a part are shown in the chat, and fewer of the past. The page of the profile shows all of them. */
#define PART_LINES 6
#define PAST_LINES 3

static const Saying partNames[ PARTS ] = { SAY_PART_SELF,  SAY_PART_LIKES,  SAY_PART_AIMS,    SAY_PART_HABITS,
                                           SAY_PART_PLANS, SAY_PART_PEOPLE, SAY_PART_MANNERS, SAY_PART_PAST };

/* One line: a statement, or a habit that is only seen, and then there is no statement. */
typedef struct
{
   AdgStatement one;
   const Habit *seen;
   Part         part;
} Line;

/* All the lines in the order of their parts. They are valid until the memory is changed. The profile is never saved,
 * because a saved one would stay as it was when something changes.
 */
typedef struct
{
   Line  *lines;
   size_t count;
   size_t counts[ PARTS ];
   size_t hidden; /* those with a password */
   Habits habits;
} Profile;

/* "Brat", "moja siostra" and "moim bratem" are about someone close. */
static xBool isCloseWord( const char *word )
{
   static char stems[ sizeof( companyWords ) / sizeof( *companyWords ) ][ STEM_BYTES ];
   static int  count = 0;
   char        stem[ STEM_BYTES ];

   for( ; companyWords[ count ] != NULL; ++count )
      stemOf( companyWords[ count ], stems[ count ] );
   stemOf( word, stem );
   for( int i = 0; i < count; ++i )
      if( strcmp( stem, stems[ i ] ) == 0 )
         return T;

   return F;
}

/* It is looked whether something in the text belongs to the user, and whether it is a person. */
static void lookForOwn( const char *text, xBool *own, xBool *close, int *count )
{
   static const char *mineWords[] = { "mój", "moja", "moje", "mojego", "mojej", "mojemu", "moi", "moich", "nasz",
                                      "nasza", "nasze", "naszego", "naszej", "nasi", "naszych", "mine", NULL };
   char               copy[ 256 ];
   Word               words[ WORDS ];

   cutText( copy, sizeof( copy ), text, strlen( text ) );
   *own   = F;
   *close = F;
   *count = cutWords( copy, words );
   for( int i = 0; i < *count; ++i )
   {
      *own   = *own || among( words[ i ].text, mineWords ) ||
             ( among( words[ i ].text, ownWords ) && strncmp( words[ i ].text, "sw", 2 ) != 0 );
      *close = *close || isCloseWord( words[ i ].text );
   }
}

/* To which part of the profile a statement belongs. PARTS is returned when it is not about the user. */
static Part partOf( const AdgMemory *memory, const AdgStatement *one )
{
   static const char   *likeVerbs[] = { "lubi", "woli", "kocha", "uwielbia", "nienawidzi", "smakuje", "podoba", "likes",
                                        "love", "loves", "prefer", "hate", "hates", NULL };
   static const char   *aimVerbs[]  = { "chce", "planuje", "zamierza", "marzy", "uczy", "wants", NULL };
   const AdgExperience *item        = one->first;
   const xBool          mine        = among( item->subject, ownNames );
   Manner               ignored;

   if( strcmp( item->relation, ADG_SAME ) == 0 )
      return PARTS;
   if( !mine )
   {
      xBool owned, close, own, person;
      int   count, number;

      lookForOwn( item->subject, &owned, &close, &count );
      lookForOwn( item->object, &own, &person, &number );
      if( ( close && ( owned || count == 1 ) ) || ( person && own ) )
         return PART_PEOPLE;
      if( !owned && !own && !isMine( item ) )
         return PARTS;
   }
   else if( readManner( item->relation, item->object, &ignored ) )
      return IIF( isReplaced( item->id ), PARTS, PART_MANNERS );
   if( isDuty( memory, item ) )
      return IIF( one->fact.answer == ADG_NO, PART_PAST, PART_PLANS );
   if( adg_is_event( item ) && item->ends >= todayOf() && isFormOf( memory, item->relation, todayVerbs ) )
      return PART_SELF;
   if( one->fact.planned || ( adg_is_event( item ) && item->ends >= todayOf() && !isPast( item->relation ) ) )
      return PART_PLANS;
   if( adg_is_event( item ) || one->fact.ended || isPast( item->relation ) )
      return PART_PAST;
   if( isTold( one ) )
      return PART_HABITS;

   return IIF( isFormOf( memory, item->relation, likeVerbs ), PART_LIKES,
               IIF( isFormOf( memory, item->relation, aimVerbs ), PART_AIMS, PART_SELF ) );
}

static int compareTimes( const void *a, const void *b )
{
   const AdgExperience *one   = ( ( const AdgStatement * )a )->first;
   const AdgExperience *other = ( ( const AdgStatement * )b )->first;

   const int64_t first = IIF( one->begins != INT64_MIN, one->begins, one->ends );
   const int64_t next  = IIF( other->begins != INT64_MIN, other->begins, other->ends );

   if( first != next )
      return IIF( first < next, -1, 1 );

   return IIF( one->id < other->id, -1, one->id > other->id );
}

static Profile findProfile( const AdgMemory *memory )
{
   Profile       found = { 0 };
   size_t        count;
   AdgStatement *all   = adg_answers( memory, INT64_MAX, NULL, NULL, NULL, &count );
   Part         *parts = grow( NULL, ( count + 1 ) * sizeof( Part ) );

   if( all == NULL )
      exit( 1 );
   found.habits = findHabits( memory, MYSELF, all, count );
   found.lines  = grow( NULL, ( count + found.habits.seenCount + 1 ) * sizeof( Line ) );
   for( size_t i = 0; i < count; ++i )
   {
      parts[ i ] = partOf( memory, &all[ i ] );
      if( parts[ i ] != PARTS && isHidden( memory, all[ i ].first, F ) )
      {
         parts[ i ] = PARTS;
         ++found.hidden;
      }
   }
   for( int part = 0; part < PARTS; ++part )
   {
      const size_t first = found.count;

      for( size_t i = 0; i < count; ++i )
         if( parts[ i ] == ( Part )part )
            found.lines[ found.count++ ] = ( Line ){ .one = all[ i ], .part = ( Part )part };
      for( size_t i = 0; part == PART_HABITS && i < found.habits.seenCount; ++i )
         found.lines[ found.count++ ] = ( Line ){ .seen = &found.habits.seen[ i ], .part = ( Part )part };
      if( part == PART_PLANS )
         qsort( found.lines + first, found.count - first, sizeof( Line ), compareTimes );
      found.counts[ part ] = found.count - first;
   }
   free( all );
   free( parts );

   return found;
}

static void freeProfile( Profile *all )
{
   free( all->lines );
   freeHabits( &all->habits );
}

/* A matter that is done is told by its name only: załatwione: kupić mleko. */
static void putLine( Text *to, const AdgMemory *memory, const Line *line )
{
   const Sentence now = NO_SENTENCE;

   if( line->seen != NULL )
   {
      putText( to, "\n• " );
      putHabit( to, line->seen, T );
      putText( to, say( SAY_CONCLUDED ) );
   }
   else if( line->one.fact.answer == ADG_NO && isDuty( memory, line->one.first ) )
   {
      putText( to, "\n• " );
      putText( to, say( SAY_CLOSED ) );
      putText( to, line->one.first->object );
   }
   else
      putShort( to, memory, &line->one, &now );
}

/* The answer to "co o mnie wiesz?". Nothing is noted as used, because it is only looked through. */
static void putProfile( Text *answer, const AdgMemory *memory, WebMark *mark )
{
   Profile found = findProfile( memory );
   size_t  put   = 0;

   if( found.count == 0 )
      putText( answer, say( SAY_PROFILE_NONE ) );
   else
      putFormat( answer, say( SAY_PROFILE_KNOWN ), found.count );
   for( size_t i = 0; i < found.count; ++i )
   {
      const Line  *line = &found.lines[ i ];
      const size_t most = IIF( line->part == PART_PAST, PAST_LINES, PART_LINES );

      if( i == 0 || line->part != line[ -1 ].part )
      {
         put = 0;
         putText( answer, "\n\n" );
         putText( answer, say( partNames[ line->part ] ) );
         putText( answer, ":" );
      }
      if( put++ < most )
      {
         putLine( answer, memory, line );
         *mark = IIF( *mark == WEB_MARK_GUESS || line->seen != NULL, WEB_MARK_GUESS, markOf( &line->one.fact ) );
      }
      else if( put == found.counts[ line->part ] )
      {
         putText( answer, "\n" );
         putFormat( answer, say( SAY_PROFILE_MORE ), put - most );
      }
   }
   if( found.hidden > 0 )
   {
      putText( answer, "\n\n" );
      putFormat( answer, say( SAY_HIDDEN ), found.hidden );
   }
   if( found.count > 0 && !brief )
   {
      putText( answer, "\n\n" );
      putText( answer, say( SAY_PROFILE_PAGE ) );
   }
   freeProfile( &found );
}

/* ---------------------------------------------------------------------------------------------
   The answers to all kinds of questions
   --------------------------------------------------------------------------------------------- */

/* The time in question stands before the answers: W piątek, 1 stycznia 2027 (wczoraj) */
static void putHeading( Text *to, const Sentence *asked )
{
   Text when = { NULL, 0, 0 };

   putWhen( &when, asked->from, asked->until, T );
   if( when.data != NULL && *when.data >= 'a' && *when.data <= 'z' )
      *when.data = ( char )( *when.data - ( 'a' - 'A' ) );
   putText( to, IIF( when.data != NULL, when.data, "" ) );
   free( when.data );
}

/* Everything with the given part as the subject or the object. */
static void putAbout( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const Answers none = { NULL, 0, F, F };

   for( int i = 0; i < 2; ++i )
   {
      Sentence part = *asked;
      Answers  found;

      part.subject = IIF( i == 0, asked->subject, NULL );
      part.object  = IIF( i == 1, asked->subject, NULL );
      found        = findAnswers( memory, &part, ADG_UNKNOWN );
      putAllFacts( answer, memory, &part, &found, mark );
      free( found.all );
   }
   noteUse( answer, memory, asked->savedUntil, asked->subject, NULL, NULL );
   noteUse( answer, memory, asked->savedUntil, NULL, NULL, asked->subject );
   if( asked->savedUntil != INT64_MAX )
      return;
   if( *mark == WEB_MARK_NONE )
   {
      putText( answer, say( SAY_ABOUT_NOTHING ) );
      putText( answer, asked->subject );
      putText( answer, "." );
      if( askSame( answer, memory, asked ) )
         return;
   }
   if( !brief )
      putFound( answer, memory, asked->subject, asked->subject,
                IIF( *mark == WEB_MARK_NONE, SAY_PERHAPS, SAY_CONNECTED ) );
   if( !brief && *mark != WEB_MARK_NONE )
      putLikelyToo( answer, memory, asked, &none, mark );
}

/* Everything that was known at the given time, in short. A password is not shown without being asked about. */
static void putKnown( Text *answer, const AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   size_t        count;
   size_t        hidden = 0;
   AdgStatement *all    = adg_answers( memory, asked->savedUntil, NULL, NULL, NULL, &count );

   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count; ++i )
      if( isHidden( memory, all[ i ].first, F ) )
         ++hidden;
      else
      {
         putShort( answer, memory, &all[ i ], asked );
         *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, markOf( &all[ i ].fact ) );
      }
   if( hidden > 0 )
   {
      putText( answer, "\n" );
      putFormat( answer, say( SAY_HIDDEN ), hidden );
   }
   free( all );
}

/* Who does not go to the pool on Fridays can still go there on other days, so "nie" is not the whole answer then. */
static xBool isForDays( const Answers *found )
{
   for( size_t i = 0; i < found->count; ++i )
      if( found->all[ i ].fact.answer != ADG_NO || !comesBack( found->all[ i ].first->object ) )
         return F;

   return found->count > 0;
}

/* The answer to a question about one statement, or about all those with one part missing. */
static void putAnswers( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const xBool     full  = asked->subject != NULL && asked->object != NULL;
   const AdgAnswer other = IIF( asked->positive, ADG_NO, ADG_YES );
   Answers         found = findAnswers( memory, asked, IIF( full, ADG_UNKNOWN, other ) );
   xBool           state = F;

   /* An event says by itself when it was, and a state does not. */
   for( size_t i = 0; i < found.count; ++i )
      state = state || !adg_is_event( found.all[ i ].first );
   if( state && isTimed( asked ) )
   {
      putHeading( answer, asked );
      putText( answer, ":\n" );
   }

   if( found.count == 0 )
      putUnknown( answer, memory, asked, mark );
   else
   {
      if( found.opposite && !( asked->positive && putFollowing( answer, memory, asked, mark ) ) )
      {
         putNotKnown( answer, asked );
         putText( answer, "\n\n" );
      }
      if( full && !comesBack( asked->object ) && isForDays( &found ) )
      {
         putText( answer, say( SAY_SOME_DAYS ) );
         putText( answer, "\n\n" );
      }
      putAllFacts( answer, memory, asked, &found, mark );

      /* Only what was shown is noted as used. */
      if( !found.apart )
         noteUse( answer, memory, asked->savedUntil, asked->subject, asked->relation, asked->object );
      for( size_t i = 0; i < found.count && found.apart; ++i )
         noteStatement( answer, memory, asked->savedUntil, found.all[ i ].first );

      if( !brief && !full && !found.opposite && !isTimed( asked ) && !looking )
         putLikelyToo( answer, memory, asked, &found, mark );
      if( found.opposite )
         offerMissing( answer, asked );
      else
         askFurther( answer, memory, asked, &found, mark );
   }
   free( found.all );
}

/* In "urodziny Oli są 14 maja" the object is a day of every year. The next one after the day base is put in day. */
static xBool isYearly( const AdgExperience *item, int64_t base, int64_t *day )
{
   char    text[ 64 ];
   Word    words[ WORDS ];
   Span    span  = { "", "" };
   int     count;
   int64_t ignored;

   if( strlen( item->object ) >= sizeof( text ) )
      return F;
   strcpy( text, item->object );
   count = cutWords( text, words );
   for( int i = 0; i < count; ++i )
      if( isDigit( *words[ i ].text ) && readNear( words, count, i, base, 1, F, &span ) > 1 )
         return adg_days( span.from, day, &ignored );

   return F;
}

/* The experience that says when it was, or NULL when nobody has said it. */
static const AdgExperience *datedOf( const AdgMemory *memory, const AdgStatement *one )
{
   const Sentence       now   = NO_SENTENCE;
   const AdgExperience *last  = latestOf( memory, one, &now );
   const AdgExperience *item  = NULL;
   const AdgExperience *dated = NULL;
   int64_t              day;

   if( isDated( last ) )
      return last;
   while( ( item = adg_find( memory, item, one->first->subject, one->first->relation, one->first->object ) ) != NULL )
      if( isDated( item ) && adg_belongs( memory, item, one->first ) )
         dated = item;
   if( dated == NULL && ( comesBack( one->first->object ) || isYearly( one->first, todayOf(), &day ) ) )
      return one->first;

   return dated;
}

/* T is returned when it is said that something happened, began or ended from the first day to the last one. */
static xBool isWithin( const AdgMemory *memory, const AdgStatement *one, int64_t first, int64_t last )
{
   const AdgExperience *item = NULL;
   const int            yes  = one->fact.answer != ADG_NO;

   while( ( item = adg_find( memory, item, one->first->subject, one->first->relation, one->first->object ) ) != NULL )
   {
      if( !isDated( item ) || item->positive != yes || !adg_belongs( memory, item, one->first ) )
         continue;
      if( IIF( adg_is_event( item ), yes && item->begins <= last && item->ends >= first,
               ( *item->from != 0 && item->begins >= first && item->begins <= last ) ||
                  ( *item->until != 0 && item->ends >= first && item->ends <= last ) ) )
         return T;
   }

   return F;
}

/* The best of the statements left is taken: of a question about the past the last one, and of any other the
 * next one, and when there is none, the last one.
 */
static int takeNearest( const AdgMemory *memory, Answers *found, xBool past )
{
   const int64_t today = todayOf();
   int64_t       least = INT64_MAX;
   int           best  = -1;

   for( size_t i = 0; i < found->count; ++i )
   {
      const AdgExperience *item  = IIF( found->all[ i ].first != NULL, datedOf( memory, &found->all[ i ] ), NULL );
      const int64_t        begun = IIF( item != NULL && item->begins != INT64_MIN, item->begins, today );
      int64_t              away;

      if( item == NULL || ( past && begun > today ) )
         continue;

      /* What is behind is farther than anything that is ahead. */
      away = IIF( !past && item->ends >= today, IIF( begun > today, begun - today, 0 ), today - begun + 10000000 );
      if( away < least )
      {
         least = away;
         best  = ( int )i;
      }
   }

   return best;
}

/* When it was, or is going to be. The nearest time comes first. */
static void putTimes( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const xBool past  = isPast( asked->relation );
   Answers     found = { NULL, 0, F, F };
   size_t      put   = 0;
   xBool       some  = F;
   int         at;

   found.all = adg_answers( memory, INT64_MAX, asked->subject, NULL, NULL, &found.count );
   if( found.all == NULL )
      exit( 1 );
   for( size_t i = 0; i < found.count; ++i )
      if( !fits( memory, asked, &found.all[ i ] ) )
         found.all[ i ].first = NULL;
      else
         some = some || ( found.all[ i ].fact.answer != ADG_NO && datedOf( memory, &found.all[ i ] ) != NULL );

   /* When it was not is told only when nothing better is known. */
   for( size_t i = 0; i < found.count && some && asked->positive; ++i )
      if( found.all[ i ].fact.answer == ADG_NO )
         found.all[ i ].first = NULL;

   while( put <= IIF( brief, 0, EXAMPLES ) && ( at = takeNearest( memory, &found, past ) ) >= 0 )
   {
      const AdgStatement one = found.all[ at ];

      if( put == 0 )
      {
         putFact( answer, memory, &one, asked, mark );
         shown          = sentenceOf( latestOf( memory, &one, asked ) );
         shown.positive = one.fact.answer != ADG_NO;
      }
      else
      {
         if( put == 1 )
         {
            putText( answer, "\n\n" );
            putText( answer, say( SAY_ALSO ) );
         }
         putShort( answer, memory, &one, asked );
      }
      noteStatement( answer, memory, INT64_MAX, one.first );
      found.all[ at ].first = NULL;
      ++put;
   }
   if( put > 1 )
      sentenceFree( &shown );
   if( put > 0 || ( !past && asked->positive && asked->subject != NULL && putHabits( answer, memory, asked, mark ) ) )
   {
      free( found.all );
      return;
   }

   for( size_t i = 0; i < found.count; ++i )
      if( found.all[ i ].first != NULL && !( past && adg_is_event( found.all[ i ].first ) ) )
      {
         unknown = T;
         if( put++ == 0 )
            putText( answer, say( SAY_WHEN_UNKNOWN ) );
         if( put <= EXAMPLES )
            putShort( answer, memory, &found.all[ i ], asked );
      }
   free( found.all );
   if( put == 0 )
      putUnknown( answer, memory, asked, mark );
   else
      offerMissing( answer, asked );
}

/* With whom it was. In "mieszkam z Anną" it is the object. */
static void putCompany( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   Answers found = { NULL, 0, F, F };
   size_t  put   = 0;
   size_t  left  = 0;
   int64_t begun;
   int64_t end;

   found.all = adg_answers( memory, INT64_MAX, asked->subject, NULL, NULL, &found.count );
   if( found.all == NULL )
      exit( 1 );
   spanOf( asked, &begun, &end );
   for( size_t i = 0; i < found.count; ++i )
      if( fits( memory, asked, &found.all[ i ] ) && found.all[ i ].fact.answer != ADG_NO &&
          ( !isTimed( asked ) || isWithin( memory, &found.all[ i ], begun, end ) ) )
         found.all[ left++ ] = found.all[ i ];
   found.count = left;
   for( size_t i = 0; i < found.count; ++i )
   {
      const AdgStatement  *one  = &found.all[ i ];
      const AdgExperience *item = latestOf( memory, one, asked );
      char                 first[ 8 ];
      WebMark              each;

      cutText( first, sizeof( first ), item->object, strcspn( item->object, " " ) );
      if( *item->with == 0 && !among( first, withWords ) )
         continue;
      if( put++ > 0 )
         putText( answer, "\n\n" );
      sentenceFree( &shown );
      shown          = sentenceOf( item );
      shown.positive = one->fact.answer != ADG_NO;
      putFact( answer, memory, one, asked, &each );
      noteStatement( answer, memory, INT64_MAX, item );
      *mark = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, each );
   }
   if( put > 1 )
      sentenceFree( &shown );
   if( put > 0 )
   {
      free( found.all );
      return;
   }

   for( size_t i = 0; i < found.count && put < EXAMPLES; ++i )
   {
      unknown = T;
      if( put++ == 0 )
         putText( answer, say( SAY_WITH_UNKNOWN ) );
      putShort( answer, memory, &found.all[ i ], asked );
      sentenceFree( &missing );
      missing      = sentenceOf( latestOf( memory, &found.all[ i ], asked ) );
      missing.form = FORM_WITH;
   }
   free( found.all );
   if( put == 0 )
      putUnknown( answer, memory, asked, mark );
   else if( put == 1 && !brief )
   {
      putText( answer, "\n\n" );
      putText( answer, say( SAY_MISSING ) );
   }
   else if( put > 1 )
      sentenceFree( &missing );
}

/* What happened, began or ended in the given time, or is going to. With only the first day given these are
 * the plans.
 */
static void putDay( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   const xBool   plans  = *asked->until == 0;
   const xBool   mine   = asked->subject != NULL && isMyself( asked->subject );
   Matter       *listed = NULL;
   Sentence      saved  = *asked;
   size_t        put    = 0;
   size_t        hidden = 0;
   size_t        count;
   int64_t       first;
   int64_t       last;
   int64_t       day;
   AdgStatement *all;

   spanOf( asked, &first, &last );
   all = IIF( plans, adg_answers( memory, INT64_MAX, NULL, NULL, NULL, &count ),
              adg_answers_on( memory, first, last, NULL, NULL, NULL, &count ) );
   if( all == NULL )
      exit( 1 );
   if( !plans )
   {
      putHeading( answer, asked );
      putText( answer, ":" );
   }
   qsort( all, count, sizeof( *all ), compareTimes );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgExperience *item = all[ i ].first;
      const xBool          ours = mine && among( item->subject, ownNames );

      if( !( asked->subject == NULL || ours || adg_same( memory, item->subject, asked->subject ) ) ||
          !( isWithin( memory, &all[ i ], first, last ) ||
             ( !plans && isYearly( item, first, &day ) && day <= last ) ) )
         continue;
      if( isHidden( memory, item, F ) )
      {
         ++hidden;
         continue;
      }
      if( put == 0 && plans )
         putText( answer, say( SAY_PLANS ) );
      putShort( answer, memory, &all[ i ], asked );
      noteStatement( answer, memory, INT64_MAX, all[ i ].first );
      *mark           = IIF( *mark == WEB_MARK_GUESS, WEB_MARK_GUESS, markOf( &all[ i ].fact ) );
      listed          = grow( listed, ( put + 1 ) * sizeof( Matter ) );
      listed[ put++ ] = matterAbout( item->subject, item->relation, item->object );
   }
   free( all );
   if( hidden > 0 )
   {
      putText( answer, IIF( answer->length > 0, "\n", "" ) );
      putFormat( answer, say( SAY_HIDDEN ), hidden );
   }
   if( put + hidden == 0 )
      putText( answer, say( IIF( plans, SAY_NO_PLANS, SAY_NOTHING_THEN ) ) );
   if( !plans && first == last && first >= todayOf() )
      putUsual( answer, memory, IIF( asked->subject != NULL, asked->subject, MYSELF ), first, listed, put, mark );
   free( listed );
   if( put + hidden > 0 )
      return;

   count = 0;
   if( !plans && first <= todayOf() && takeSaved( &saved ) )
      for( const AdgExperience *item = NULL;
           ( item = adg_find_between( memory, item, saved.savedFrom, saved.savedUntil, NULL, NULL, NULL ) ) != NULL; )
         ++count;
   if( count > 0 && !brief )
   {
      putText( answer, "\n" );
      putFormat( answer, say( SAY_SAVED_THEN ), count, asked->from );
   }
}

/* What has still to be done: everything, or only what has to be bought. */
static void putTasks( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   size_t        open = 0;
   size_t        count;
   int64_t       begun;
   int64_t       end;
   Text          more = { NULL, 0, 0 };
   AdgStatement *all  = adg_answers( memory, INT64_MAX, NULL, NULL, NULL, &count );

   if( all == NULL )
      exit( 1 );
   spanOf( asked, &begun, &end );
   for( size_t i = 0; i < count; ++i )
   {
      const AdgExperience *item = all[ i ].first;
      char                 first[ 64 ];

      cutText( first, sizeof( first ), item->object, strcspn( item->object, " " ) );
      if( !isOpen( memory, &all[ i ], asked->subject ) ||
          ( asked->object != NULL && !isSameVerb( memory, asked->object, first ) ) ||
          ( isTimed( asked ) && ( !isDated( item ) || item->begins > end || item->ends < begun ) ) )
         continue;
      ++open;
      putShort( &more, memory, &all[ i ], asked );
      noteStatement( answer, memory, INT64_MAX, all[ i ].first );
   }
   free( all );
   if( open == 0 )
   {
      putText( answer, say( SAY_NO_TASKS ) );
      return;
   }
   *mark = WEB_MARK_SURE;
   putFormat( answer, say( SAY_TASKS ), open );
   putText( answer, more.data );
   putText( answer, IIF( brief, "", "\n\n" ) );
   putText( answer, IIF( brief, "", say( SAY_TASK_HINT ) ) );
   free( more.data );
}

/* What was known at the given time, about everything or about one person. */
static void putMemories( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   Text known = { NULL, 0, 0 };

   if( asked->form == FORM_ABOUT )
      putAbout( &known, memory, asked, mark );
   else
      putKnown( &known, memory, asked, mark );
   putHeading( answer, asked );
   putText( answer, say( IIF( known.data != NULL, SAY_KNEW, SAY_KNEW_NOTHING ) ) );
   if( known.data != NULL )
   {
      putText( answer, IIF( *known.data == '\n', "", "\n" ) );
      put( answer, known.data, known.length );
   }
   free( known.data );
}

/* What comes back on the same day of the week. When nothing is known about it, the question is answered in another
 * way: when it is or was, or what it is.
 */
static void putRegular( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   Sentence other = *asked;

   if( asked->positive && putHabits( answer, memory, asked, mark ) )
      return;
   other.form = IIF( asked->object != NULL, FORM_WHEN, FORM_QUESTION );
   if( asked->object != NULL )
      putTimes( answer, memory, &other, mark );
   else
      putAnswers( answer, memory, &other, mark );
}

/* A question is answered from the memory. */
static void answerQuestion( Text *answer, AdgMemory *memory, const Sentence *asked, WebMark *mark )
{
   *mark   = WEB_MARK_NONE;
   unknown = F;
   if( asked->savedUntil != INT64_MAX && asked->form != FORM_RECORDS )
   {
      putMemories( answer, memory, asked, mark );
      return;
   }

   switch( asked->form )
   {
      case FORM_RECORDS: putRecords( answer, memory, asked ); break;
      case FORM_ABOUT:   putAbout( answer, memory, asked, mark ); break;
      case FORM_WHEN:    putTimes( answer, memory, asked, mark ); break;
      case FORM_WITH:    putCompany( answer, memory, asked, mark ); break;
      case FORM_DAY:     putDay( answer, memory, asked, mark ); break;
      case FORM_TASKS:   putTasks( answer, memory, asked, mark ); break;
      case FORM_HABITS:  putRegular( answer, memory, asked, mark ); break;
      case FORM_PROFILE: putProfile( answer, memory, mark ); break;
      default:           putAnswers( answer, memory, asked, mark );
   }
}

/* A record is saved and shown with its parts divided, so that a mistake is seen at once, and with marked also
 * whether it is assumed or settled. Its number is returned, or 0 when it is not saved.
 */
static uint64_t keepOne( Text *answer, AdgMemory *memory, AdgKind kind, const Sentence *sentence, const char *object,
                         xBool positive, xBool marked )
{
   const uint64_t id  = keep( memory, kind, sentence, object, positive );
   AdgExperience  one = keyOf( sentence );

   if( answer->length > 0 )
      putText( answer, "\n" );
   if( id == 0 )
   {
      putText( answer, say( SAY_MEMORY_SAVE ) );
      return 0;
   }

   one.object = ( char * )object;
   putFormat( answer, say( SAY_KEPT ), id );
   putParts( answer, " | ", &one, positive, T );
   if( kind != ADG_HEARD && marked )
      putText( answer, say( IIF( kind == ADG_ASSUMED, SAY_ASSUMED, SAY_DECIDED ) ) );
   if( sentence->source != NULL )
   {
      putText( answer, " (" );
      putText( answer, sentence->source );
      putText( answer, ")" );
   }

   return id;
}

/* A statement just saved can need a question: when it contradicts something, when it has a word
 * similar to a known one, or when an earlier place may not be true any more.
 */
static xBool askAfterSaving( Text *answer, const AdgMemory *memory, const Sentence *one, WebMark *mark )
{
   const Sentence      now       = NO_SENTENCE;
   const AdgExperience key       = keyOf( one );
   const AdgStatement  statement = adg_statement( memory, INT64_MAX, &key );
   const AdgFact       fact      = statement.fact;

   if( fact.answer == ADG_CONFLICT )
   {
      putText( answer, "\n\n" );
      putFact( answer, memory, &statement, &now, mark );
      putText( answer, "\n\n" );
      unsettled = doubtOf( one );
      putAsking( answer, &unsettled, SAY_TRUE, NULL );
      return T;
   }

   /* Somebody else says something other than the user. The answer of the user stays. */
   if( one->source != NULL && fact.certainty > 0 && ( fact.answer == ADG_YES ) != one->positive )
   {
      putText( answer, "\n\n" );
      putText( answer, say( SAY_USER_SAID ) );
      putStated( answer, memory, latestOf( memory, &statement, &now ), T, F );
      putText( answer, ".\n" );
      unsettled = doubtOf( one );
      putAsking( answer, &unsettled, SAY_TRUE, NULL );
      return T;
   }

   if( askSame( answer, memory, one ) )
      return T;
   if( one->source == NULL && statement.count == 1 && fact.certainty > 0 && !isTimed( one ) &&
       askRule( answer, memory, one ) )
   {
      *mark = WEB_MARK_GUESS;
      return T;
   }

   /* It is asked only when the statement is new. */
   return one->positive && one->source == NULL && fact.confirmed == 1 && fact.certainty > 0 &&
          ( askPresent( answer, memory, one ) || askEarlier( answer, memory, one ) );
}

/* T is returned when it is said that something known is not true any more: Ala już nie lubi kawy. Jednak idę
 * jutro do lekarza.
 */
static xBool isEnding( const AdgMemory *memory, const Sentence *sentence, const char *object )
{
   Sentence  one = *sentence;
   AdgAnswer known;

   one.object = ( char * )object;
   known      = factOf( memory, &one ).answer;

   return sentence->changed && sentence->source == NULL &&
          ( known == IIF( sentence->positive, ADG_NO, ADG_YES ) || known == ADG_CONFLICT );
}

/* T is returned for a wish about the program: chcę krótkich odpowiedzi. */
static xBool isWish( const Sentence *sentence, Manner *wish )
{
   if( sentence->source != NULL || !isMyself( sentence->subject ) ||
       !readManner( sentence->relation, sentence->object, wish ) )
      return F;
   spanOf( sentence, &wish->first, &wish->last );
   wish->wanted = wish->wanted == sentence->positive;

   return T;
}

/* T is returned when the user says about a matter something else than before: muszę kupić mleko, when it was already
 * bought, or nie muszę kupić mleka. Here the last word decides, and nothing is contradicted. So it is with a wish
 * about the program.
 */
static xBool isLastWord( const AdgMemory *memory, const Sentence *sentence, const char *object )
{
   Sentence      one = *sentence;
   AdgExperience key;
   AdgFact       known;
   Manner        ignored;
   xBool         wish;

   one.object = ( char * )object;
   key        = keyOf( &one );
   known      = factOf( memory, &one );
   wish       = isWish( &one, &ignored );

   return sentence->source == NULL && !known.reported && !known.assumed && !known.ended &&
          ( known.answer == IIF( sentence->positive, ADG_NO, ADG_YES ) || ( wish && known.answer == ADG_CONFLICT ) ) &&
          ( wish || isDuty( memory, &key ) );
}

/* When the program can begin by itself: między 8 a 21; między 9:30 a 20. */
static void putHours( Text *to, Saying saying )
{
   int  limits[ 2 ];
   char hours[ 2 ][ 16 ];

   limitsOf( &limits[ 0 ], &limits[ 1 ] );
   for( int i = 0; i < 2; ++i )
      if( limits[ i ] % 60 == 0 )
         snprintf( hours[ i ], sizeof( hours[ i ] ), "%d", limits[ i ] / 60 );
      else
         snprintf( hours[ i ], sizeof( hours[ i ] ), "%d:%02d", limits[ i ] / 60, limits[ i ] % 60 );
   putFormat( to, say( saying ), hours[ 0 ], hours[ 1 ] );
}

/* A wish is in force at once, and it is told what the program is going to do. */
static void followWish( Text *answer, const AdgMemory *memory, const Manner *wish )
{
   static const Saying effects[ MANNER_KINDS ][ 2 ] = { { SAY_ANSWER_FULL, SAY_ANSWER_SHORT },
                                                        { SAY_ASK_NOT, SAY_ASK_DAILY },
                                                        { SAY_REMIND_NOT, SAY_REMIND_DAILY },
                                                        { SAY_TALK, SAY_SILENT } };

   loadManners( memory );
   putText( answer, "\n" );
   if( *wish->topic != 0 )
      putText( answer, say( IIF( wish->kind == MANNER_QUESTIONS, IIF( wish->wanted, SAY_TOPIC_ASK, SAY_NEVER ),
                                 IIF( wish->wanted, SAY_TOPIC_REMIND, SAY_TOPIC_NOT ) ) ) );
   else if( isLimit( wish ) || ( wish->kind == MANNER_SILENCE && !wish->wanted && isAlways( wish ) ) )
      putHours( answer, SAY_TALK_HOURS );
   else
      putFormat( answer, say( effects[ wish->kind ][ wish->wanted ] ),
                 IIF( isAlways( wish ), "", say( SAY_AT_THAT_TIME ) ) );
   putText( answer, " " );
   putText( answer, say( SAY_UNDO ) );
}

/* A statement is saved, as several records when it has several objects. */
static xBool saveStatement( Text *answer, AdgMemory *memory, AdgKind kind, const Sentence *sentence, WebMark *mark )
{
   char     *parts[ WORDS ];
   char     *copy;
   const int count = cutObjects( sentence, parts, &copy );
   uint64_t  id    = 0;
   xBool     saved = T;
   xBool     asks  = F;
   Manner    wish;

   for( int i = 0; i < count && saved; ++i )
   {
      const xBool   last = kind != ADG_ASSUMED && isLastWord( memory, sentence, parts[ i ] );
      const AdgKind each = IIF( last || isEnding( memory, sentence, parts[ i ] ), ADG_DECIDED, kind );
      Sentence      one  = *sentence;

      /* A matter is open also after its last day, so it is open again without it. */
      one.slip = 0;
      if( last && one.positive && strcmp( one.from, one.until ) != 0 && !isWish( sentence, &wish ) )
      {
         *one.from  = 0;
         *one.until = 0;
         keep( memory, ADG_DECIDED, &one, parts[ i ], T );
         strcpy( one.from, sentence->from );
         strcpy( one.until, sentence->until );
      }
      one.slip = IIF( i == 0, sentence->slip, 0 );
      id       = keepOne( answer, memory, each, &one, parts[ i ], sentence->positive, each == kind || !last );
      saved    = id != 0;
      if( each == ADG_DECIDED )
         id = 0;
   }

   if( saved && count == 1 && kind != ADG_ASSUMED && isWish( sentence, &wish ) )
      followWish( answer, memory, &wish );
   else
      for( int i = 0; i < count && saved && !asks; ++i )
      {
         Sentence one = *sentence;

         one.object = parts[ i ];
         asks       = askAfterSaving( answer, memory, &one, mark );
      }
   free( copy );
   if( !saved || asks )
      return saved;

   sentenceFree( &kept );
   if( count == 1 && sentence->source == NULL )
   {
      kept          = copySentence( sentence );
      kept.positive = sentence->positive;
      kept.guess    = kind == ADG_ASSUMED;
      kept.slip     = id;
   }

   return T;
}

/* The next message can be only the day on which the matter has to be done. */
static void askWhen( Text *answer, const Sentence *matter, Saying question )
{
   sentenceFree( &missing );
   missing      = copySentence( matter );
   missing.slip = matter->slip;
   missing.form = FORM_WHEN;
   missing.done = T;
   putText( answer, "\n" );
   putText( answer, say( question ) );
}

/* The question that waits is settled. When two words turn out to be the same, the sentence
 * in which they were met is answered again, because more can be known about it now.
 */
static xBool settle( Text *answer, AdgMemory *memory, xBool yes, WebMark *mark )
{
   Sentence            settled = unsettled;
   Sentence            again   = waiting;
   const AdgExperience key     = keyOf( &settled );
   const AdgFact       before  = factOf( memory, &settled );
   const xBool         event   = adg_is_event( &key );
   const xBool         stays   = yes != settled.done; /* a matter that is done does not have to be done any more */
   xBool               saved   = T;

   /* A matter that was not done on its day is not for that day any more. */
   if( stays && settled.done && event )
      saved = keep( memory, ADG_DECIDED, &settled, settled.object, F ) != 0;

   /* What was so has ended now, or on the given day, and it was not untrue before. A matter that is not done stays
    * open without its last day.
    */
   if( IIF( stays, settled.done, !event ) )
   {
      strcpy( settled.from, settled.since );
      *settled.until = 0;
   }

   if( !saved || keep( memory, ADG_DECIDED, &settled, settled.object, stays ) == 0 )
   {
      putText( answer, say( SAY_MEMORY_SAVE ) );
      return F;
   }
   unsettled = ( Sentence )NO_SENTENCE;
   waiting   = ( Sentence )NO_SENTENCE;
   dropPending();

   putText( answer, say( SAY_SETTLED ) );
   if( before.answer == IIF( yes, ADG_NO, ADG_YES ) && !before.planned && !settled.done )
      putText( answer, say( SAY_OTHERWISE ) );
   if( settled.done )
   {
      putText( answer, " " );
      putText( answer, say( IIF( yes, SAY_TASK_DONE, SAY_TASK_OPEN ) ) );
      putText( answer, settled.object );
      putText( answer, "." );
      if( !yes )
         askWhen( answer, &settled, SAY_NEW_TIME );
   }
   else if( strcmp( settled.relation, ADG_SAME ) != 0 )
   {
      const AdgExperience saved = keyOf( &settled );

      putText( answer, "\n" );
      putState( answer, memory, &settled, mark );
      settled.positive = yes;
      if( adg_statement( memory, INT64_MAX, &saved ).count == 1 && !isTimed( &settled ) &&
          askRule( answer, memory, &settled ) )
         *mark = WEB_MARK_GUESS;
   }
   else
   {
      const AdgExperience same = keyOf( &settled );

      putText( answer, " " );
      putSentence( answer, &same, yes, F );
      putText( answer, "." );
      if( yes && again.text != NULL )
      {
         if( isEnding( memory, &again, again.object ) )
            keep( memory, ADG_DECIDED, &again, again.object, F );
         putText( answer, "\n\n" );
         answerQuestion( answer, memory, &again, mark );
      }
   }
   sentenceFree( &settled );
   sentenceFree( &again );

   return T;
}

/* One statement is denied and the other confirmed, and both are settled. A slip is corrected in its
 * own record, because it was never true. The time and the person stay when nothing else was said
 * about them.
 */
static xBool putRight( Text *answer, AdgMemory *memory, const Sentence *wrong, const Sentence *right, WebMark *mark )
{
   const AdgFact before = factOf( memory, wrong );
   Sentence      better = *right;

   putText( answer, say( SAY_CORRECTED ) );
   if( !isTimed( &better ) )
   {
      strcpy( better.from, wrong->from );
      strcpy( better.until, wrong->until );
   }
   if( *better.with == 0 )
      strcpy( better.with, wrong->with );
   better.slip = wrong->slip;
   if( better.slip != 0 )
      return saveStatement( answer, memory, IIF( wrong->guess, ADG_ASSUMED, ADG_HEARD ), &better, mark );

   return ( ( before.answer == ADG_NO && before.certainty == 100 ) ||
            keepOne( answer, memory, ADG_DECIDED, wrong, wrong->object, F, T ) ) &&
          saveStatement( answer, memory, ADG_DECIDED, &better, mark );
}

/* T is returned for one word with two endings: chleb and chleba, mama and mamie. Words that are only similar, as
 * samochód and samolot, are not enough to close a matter.
 */
static xBool isSameStem( const char *word, const char *other )
{
   static const char *ends[] = { "", "a", "ą", "e", "ę", "i", "o", "u", "y", "em", "ie", "om", "ów", "ej", "ym", "im",
                                 "mi", "ach", "ami", "owi", "iem", "ego", "emu", "ych", "ich", NULL };
   size_t             same   = 0;

   while( word[ same ] != 0 && ( word[ same ] | 32 ) == ( other[ same ] | 32 ) )
      ++same;
   while( same > 0 && ( word[ same ] & 0xC0 ) == 0x80 ) /* not in the middle of a letter */
      --same;

   return same > 1 && among( word + same, ends ) && among( other + same, ends );
}

/* T is returned when each of the words that matter is also among the others, perhaps in another form. */
static xBool areAmong( const AdgMemory *memory, const Word *words, int count, const Word *others, int number )
{
   for( int i = 0; i < count; ++i )
   {
      xBool found = isOf( &words[ i ], closedWords );

      for( int j = 0; j < number && !found; ++j )
         found = adg_same( memory, words[ i ].text, others[ j ].text ) ||
                 isSameStem( words[ i ].text, others[ j ].text );
      if( !found )
         return F;
   }

   return T;
}

/* The open matters that are done according to the text: "kupione", "mleko kupione" or "kupiłam mleko". The
 * verb has to be the same, and so have the other words, when there are any: "kupiłam bilet do kina" does not close
 * "kupić bilet na samolot", nor does "kupiłam chleb" close "kupić chleb i masło orzechowe". F is returned when
 * there is no such matter. When several fit, it is asked which one is meant, and the next message can be only
 * "mleko". After a question, or after what the program has brought up, "kupione" is only about that. What happened long
 * before a matter was told does not close it. The text as it was understood is NULL when it is not a sentence.
 */
static xBool closeTasks( Text *answer, AdgMemory *memory, const char *text, const Sentence *said, xBool *saved )
{
   char         *copy   = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   xBool         any    = F;
   char          root[ 80 ] = "";
   size_t        count;
   size_t        found  = 0;
   Word          words[ WORDS ];
   int           number;
   int           verb   = -1;
   xBool         going;      /* "byłam u lekarza" closes also "iść do lekarza" */
   xBool         alone;
   xBool         same   = T; /* all the matters found are about the same thing */
   int64_t       first  = todayOf();
   int64_t       last   = first;
   Sentence     *about  = IIF( unsettled.text != NULL, &unsettled, &shown );
   const char   *known  = about->object;
   Sentence      done[ EXAMPLES ];
   AdgStatement *all;

   cutEnd( copy );
   number = cutWords( copy, words );
   for( int i = 0; i < number; )
      if( isOf( &words[ i ], alreadyWords ) || isOf( &words[ i ], ownNames ) || isOf( &words[ i ], beWords ) )
         removeWords( words, &number, i, 1 );
      else
         ++i;
   for( int i = 0; i < number && verb < 0; ++i )
   {
      any  = isOf( &words[ i ], doneWords );
      verb = IIF( any ||
                     ( isPast( words[ i ].text ) && isFirstPerson( words[ i ].text ) &&
                       rootOf( words[ i ].text, root, sizeof( root ) ) ) ||
                     cutRoot( words[ i ].text, doneEnds, sizeof( doneEnds ) / sizeof( *doneEnds ),
                              root, sizeof( root ) ),
                  i, -1 );
   }
   for( int i = 0; i < number; ++i )
      verb = IIF( isOf( &words[ i ], notWords ), -1, verb );
   going = verb >= 0 && !any && isGoing( words[ verb ].text );
   if( verb >= 0 )
      removeWords( words, &number, verb, 1 );

   alone = number == 0 && known != NULL && ( unsettled.text != NULL || isBegun() || isMatter( memory, about ) );
   if( verb < 0 || ( alone && !( about->subject != NULL && among( about->subject, ownNames ) ) ) )
   {
      free( copy );
      return F;
   }

   if( said != NULL && isTimed( said ) )
      spanOf( said, &first, &last );
   all = adg_answers( memory, INT64_MAX, NULL, NULL, NULL, &count );
   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count; ++i )
   {
      char  object[ 256 ];
      char  own[ 80 ];
      char  bare[ 80 ] = "";
      Word  parts[ WORDS ];
      int   size;
      xBool several = F;
      xBool fitting;

      if( !isOpen( memory, &all[ i ], MYSELF ) || strlen( all[ i ].first->object ) >= sizeof( object ) ||
          ( alone && !adg_same( memory, known, all[ i ].first->object ) ) ||
          last < adg_day_of( all[ i ].first->when ) - 1 )
         continue;
      strcpy( object, all[ i ].first->object );
      size    = cutWords( object, parts );
      cutRoot( parts[ 0 ].text, verbEnds, sizeof( verbEnds ) / sizeof( *verbEnds ), bare, sizeof( bare ) );
      fitting = any || adg_compare_text( bare, root ) == 0 ||
                ( rootOf( parts[ 0 ].text, own, sizeof( own ) ) && adg_compare_text( own, root ) == 0 );
      if( !fitting && going && size > 1 && isGoing( parts[ 0 ].text ) )
         fitting = ( alone || areAmong( memory, parts + 1, size - 1, words, number ) ) &&
                   !( adg_is_event( all[ i ].first ) && all[ i ].first->begins > last );
      for( int j = 1; j < size; ++j )
         several = several || isOf( &parts[ j ], andWords );
      if( !fitting || !( number == 0 || size < 2 || areAmong( memory, parts + 1, size - 1, words, number ) ||
                         ( !several && areAmong( memory, words, number, parts + 1, size - 1 ) ) ) )
         continue;

      /* After a question or a reminder it is known which one is done. */
      if( known != NULL && adg_same( memory, known, all[ i ].first->object ) )
      {
         while( found > 0 && !adg_same( memory, known, done[ 0 ].object ) )
            if( --found < EXAMPLES )
               sentenceFree( &done[ found ] );
         same = T;
      }
      else if( known != NULL && found > 0 && adg_same( memory, known, done[ 0 ].object ) )
         continue;
      if( found < EXAMPLES )
         done[ found ] = sentenceOf( all[ i ].first );
      ++found;
      same = same && found <= EXAMPLES && adg_same( memory, done[ 0 ].object, all[ i ].first->object );
   }
   free( all );
   free( copy );
   if( found == 0 )
      return F;

   dropPending();
   putText( answer, IIF( answer->length > 0, "\n\n", "" ) );
   if( !same )
   {
      putText( answer, say( SAY_TASK_WHICH ) );
      halfDone = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   }
   for( size_t i = 0; i < found && i < EXAMPLES; ++i )
   {
      const AdgExperience key = keyOf( &done[ i ] );

      if( !same )
      {
         putText( answer, "\n• " );
         putSentence( answer, &key, T, F );
      }
      else if( *saved )
      {
         if( !adg_is_event( &key ) )
         {
            *done[ i ].from  = 0;
            *done[ i ].until = 0;
         }
         *saved = keep( memory, ADG_DECIDED, &done[ i ], done[ i ].object, F ) != 0;
         if( i == 0 || !*saved )
         {
            putText( answer, say( IIF( *saved, SAY_TASK_DONE, SAY_MEMORY_SAVE ) ) );
            putText( answer, IIF( *saved, done[ i ].object, "" ) );
            putText( answer, IIF( *saved, ".", "" ) );
         }
      }
      sentenceFree( &done[ i ] );
   }

   return T;
}

/* "Byłam dziś u lekarza" says that the plan "idę dziś do lekarza" has come true, and "nie byłam u lekarza" that it has
 * not. Without a day it is about a plan for the last week.
 */
static void closePlans( Text *answer, AdgMemory *memory, const Sentence *said )
{
   const AdgExperience key    = keyOf( said );
   const int64_t       today  = todayOf();
   const Matter        matter = matterAbout( said->subject, said->relation, said->object );
   Sentence            plans[ EXAMPLES ];
   int                 found  = 0;
   size_t              count;
   int64_t             first;
   int64_t             last;
   AdgStatement       *all;

   spanOf( said, &first, &last );
   if( said->source != NULL || said->guess || !isPast( said->relation ) || !among( said->subject, ownNames ) ||
       ( isTimed( said ) && !( adg_is_event( &key ) && first == last && first <= today ) ) )
      return;
   if( !isTimed( said ) )
   {
      first = today - 7;
      last  = today;
   }
   all = adg_answers_on( memory, first, last, NULL, NULL, NULL, &count );
   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count && found < EXAMPLES; ++i )
   {
      const AdgExperience *item = all[ i ].first;
      Matter               plan;

      if( all[ i ].fact.answer != ADG_YES || !all[ i ].fact.planned || !adg_is_event( item ) ||
          item->begins != item->ends || !among( item->subject, ownNames ) || isDuty( memory, item ) )
         continue;
      plan = matterAbout( item->subject, item->relation, item->object );
      if( isSameMatter( &plan, &matter ) )
         plans[ found++ ] = sentenceOf( item );
   }
   free( all );
   for( int i = 0; i < found; ++i )
   {
      AdgExperience plan = keyOf( &plans[ i ] );

      if( keep( memory, ADG_DECIDED, &plans[ i ], plans[ i ].object, said->positive ) != 0 )
      {
         plan.from  = "";
         plan.until = "";
         putText( answer, "\n" );
         putText( answer, say( IIF( said->positive, SAY_PLAN_DONE, SAY_PLAN_FAILED ) ) );
         putSentence( answer, &plan, T, F );
         putText( answer, "." );
      }
      sentenceFree( &plans[ i ] );
   }
}

/* ---------------------------------------------------------------------------------------------
   Questions of the user that had no answer
   --------------------------------------------------------------------------------------------- */

static void removeOpen( OpenList *list, int at )
{
   --list->count;
   memmove( list->all + at, list->all + at + 1, ( size_t )( list->count - at ) * sizeof( Open ) );
}

/* The oldest one is left out when there is no more room. */
static void addOpen( OpenList *list, Open one )
{
   if( list->count == OPEN_ROOM )
      removeOpen( list, 0 );
   list->all[ list->count++ ] = one;
}

/* After the header each question has its own line, with its times and its text as in Open. A file that was
 * lost does no harm, because then nothing is asked back. The data of the list has to be freed.
 */
static OpenList readOpen( void )
{
   OpenList list = { .count = 0 };
   char    *line = NULL;
   long     size;

   list.data = readFile( openFile, &size );
   if( list.data != NULL && size > 0 )
   {
      list.lost = strncmp( list.data, OPEN_HEADER "\n", strlen( OPEN_HEADER ) + 1 ) != 0;
      line      = IIF( list.lost, NULL, strchr( list.data, '\n' ) + 1 );
   }
   while( line != NULL )
   {
      Open  one  = { NULL, 0, 0, 0 };
      char *next = strchr( line, '\n' );
      int   at   = 0;

      if( next != NULL )
         *next++ = 0;
      line[ strcspn( line, "\r" ) ] = 0;
      if( sscanf( line, "%" SCNd64 "\t%" SCNu64 "\t%" SCNd64 "\t%n", &one.when, &one.times, &one.askedAt, &at ) == 3 &&
          at > 0 && line[ at ] != 0 )
      {
         one.text = line + at;
         addOpen( &list, one );
      }
      line = next;
   }

   return list;
}

static void writeOpen( Text *note, const OpenList *list )
{
   char *temporary = NULL;
   FILE *file      = IIF( list->lost, NULL, adg_temp_open( openFile, &temporary ) );

   if( file != NULL )
   {
      fputs( OPEN_HEADER "\n", file );
      for( int i = 0; i < list->count; ++i )
         fprintf( file, "%" PRId64 "\t%" PRIu64 "\t%" PRId64 "\t%s\n", list->all[ i ].when, list->all[ i ].times,
                  list->all[ i ].askedAt, list->all[ i ].text );
      if( adg_temp_close( file, openFile, temporary ) )
         return;
   }
   putText( note, "\n\n" );
   putText( note, say( SAY_ASKED_SAVE ) );
}

/* The place of the same question, perhaps with another mark at its end, or -1. */
static int findOpen( const OpenList *list, const char *text )
{
   char one[ 256 ];
   char other[ 256 ];

   cutText( one, sizeof( one ), text, strlen( text ) );
   cutEnd( one );
   for( int i = 0; i < list->count; ++i )
   {
      cutText( other, sizeof( other ), list->all[ i ].text, strlen( list->all[ i ].text ) );
      cutEnd( other );
      if( adg_compare_text( one, other ) == 0 )
         return i;
   }

   return -1;
}

/* A question without an answer is kept, to be asked back on another day. A question with a day in it, such as
 * "wczoraj", would mean another day then, and one about a password should not stand on the screen. In "czy lubisz
 * kawę?" the program itself is asked.
 */
static void keepOpen( Text *note, const AdgMemory *memory, const Sentence *asked, const char *text )
{
   static const char *yourEnds[] = { "sz", "steś", "łeś", "łaś" };
   char               line[ 200 ];
   char               verb[ 64 ] = "";
   OpenList           list;
   int                at;

   if( strlen( text ) >= sizeof( line ) || isTimed( asked ) || adg_secret( memory, text ) )
      return;
   if( asked->relation != NULL )
      verbOf( asked->relation, verb, sizeof( verb ) );
   for( size_t i = 0; i < sizeof( yourEnds ) / sizeof( *yourEnds ); ++i )
      if( endsWith( verb, yourEnds[ i ] ) )
         return;

   strcpy( line, text );
   for( char *c = line; *c != 0; ++c )
      if( isSpace( *c ) )
         *c = ' ';
   list = readOpen();
   at   = findOpen( &list, line );
   if( at >= 0 )
      removeOpen( &list, at );
   addOpen( &list, ( Open ){ line, ( int64_t )time( NULL ), 0, 0 } );
   writeOpen( note, &list );
   free( list.data );
}

/* The user cannot answer the question that was asked back, or does not want to. */
static void noteBack( Text *note, const char *text, Reply said )
{
   OpenList  list = readOpen();
   const int at   = findOpen( &list, text );

   if( at >= 0 && said == REPLY_NEVER )
      removeOpen( &list, at );
   else if( at >= 0 && said == REPLY_LATER && list.all[ at ].times > 0 )
      --list.all[ at ].times;
   if( at >= 0 && said != REPLY_UNSURE )
      writeOpen( note, &list );
   free( list.data );
}

/* T is returned when the last question has no answer and the next message can bring it. */
static xBool canBeTold( void )
{
   return unknown && ( missing.text != NULL || ( unsettled.text != NULL && unsettled.wait == WAIT_OFFER ) );
}

/* It is looked whether a question has an answer by now. When it has none, its answer can come with the next
 * message, as after the question itself.
 */
static xBool isStillOpen( AdgMemory *memory, const char *question )
{
   Sentence asked = NO_SENTENCE;
   Text     text  = { NULL, 0, 0 };
   WebMark  mark  = WEB_MARK_NONE;

   dropPending();
   unknown = F;
   looking = T;
   if( understand( memory, question, NULL, F, &asked ) == SAYINGS && asked.form != FORM_STATEMENT )
      answerQuestion( &text, memory, &asked, &mark );
   looking = F;
   sentenceFree( &asked );
   free( text.data );

   return canBeTold();
}

/* The latest question of the user that still has no answer is asked back, or with again the one asked back today.
 * Those answered by now are left out of the file, and so are those asked back too many times.
 */
static xBool askBack( Text *to, AdgMemory *memory, Saying title, xBool daily, xBool again )
{
   const int64_t now     = ( int64_t )time( NULL );
   OpenList      list    = readOpen();
   Text          note    = { NULL, 0, 0 };
   int           at      = list.count;
   xBool         found   = F;
   xBool         written = T;

   while( !found && --at >= 0 )
   {
      const Open        *one   = &list.all[ at ];
      const AdgStatement seen  = { .saved = one->when, .asked = one->times, .askedAt = one->askedAt };
      const xBool        today = one->askedAt != 0 && adg_day_of( one->askedAt ) == todayOf();

      if( IIF( again, !today, adg_day_of( one->when ) >= todayOf() || !adg_can_ask( &seen, now, daily ) ) ||
          isAvoided( MANNER_QUESTIONS, one->text ) )
         continue;
      unknown = F;
      found   = ( again || one->times < OPEN_TIMES ) && isStillOpen( memory, one->text );
      if( found || unknown )
         continue;
      removeOpen( &list, at );
      written = F;
   }

   if( found )
   {
      Open *one = &list.all[ at ];

      if( !again )
      {
         ++one->times;
         one->askedAt = now;
         written      = F;
      }
      openText = memcpy( grow( NULL, strlen( one->text ) + 1 ), one->text, strlen( one->text ) + 1 );
      putText( to, say( title ) );
      putFormat( to, say( SAY_QUOTED ), one->text );
      putText( to, "\n" );
      putText( to, say( SAY_WHY_OPEN ) );
      putText( to, "\n" );
      putText( to, say( IIF( unsettled.text != NULL, SAY_IF_KNOWN,
                             IIF( missing.form == FORM_WHEN, SAY_WHEN_MISSING, SAY_MISSING ) ) ) );
      putText( to, say( SAY_OR_LATER ) );
   }
   if( !written )
      writeOpen( &note, &list );
   if( found && note.data != NULL )
      put( to, note.data, note.length );
   free( note.data );
   free( list.data );

   return found;
}

/* The answer to a request for what is not known. */
static xBool listOpen( Text *answer )
{
   AdgMemory *memory = openMemory( answer );
   OpenList   list;
   Text       lines = { NULL, 0, 0 };
   int        count = 0;
   int        before;

   if( memory == NULL )
      return F;

   list   = readOpen();
   before = list.count;
   for( int i = list.count - 1; i >= 0; --i )
   {
      isStillOpen( memory, list.all[ i ].text );
      if( unknown )
      {
         ++count;
         putText( &lines, "\n• " );
         putText( &lines, list.all[ i ].text );
      }
      else
         removeOpen( &list, i );
   }
   dropPending();
   if( count == 0 )
      putText( answer, say( SAY_NO_OPEN ) );
   else
   {
      putFormat( answer, say( SAY_OPEN ), count );
      putText( answer, lines.data );
   }
   if( count < before )
      writeOpen( answer, &list );
   free( lines.data );
   free( list.data );
   adg_close( memory );

   return T;
}

/* ---------------------------------------------------------------------------------------------
   What the program brings up by itself
   --------------------------------------------------------------------------------------------- */

/* The open matter of the user whose last day has passed first, or NULL. */
static const AdgExperience *findLate( const AdgMemory *memory, xBool daily )
{
   const AdgExperience *late  = NULL;
   int64_t              least = todayOf();
   size_t               count;
   AdgStatement        *all   = adg_answers( memory, INT64_MAX, NULL, NULL, NULL, &count );

   if( all == NULL )
      exit( 1 );
   for( size_t i = 0; i < count; ++i )
   {
      const int64_t last = lastDayOf( memory, &all[ i ] );

      if( last >= least || !adg_can_ask( &all[ i ], ( int64_t )time( NULL ), daily ) ||
          isHidden( memory, all[ i ].first, F ) || natureOf( memory, all[ i ].first ) == ADG_PRIVATE )
         continue;
      late  = all[ i ].first;
      least = last;
   }
   free( all );

   return late;
}

/* The next question of the program is put. What was to be done or to happen before today comes first, then
 * contradictions, the questions of the user without an answer, and the least certain matter. Every fifth
 * question of the day is drawn from all matters. The number of the experience it is about is returned,
 * OPEN_ID for a question of the user, or 0 when there is nothing to ask about.
 */
static uint64_t putNext( Text *to, AdgMemory *memory, xBool daily, WebMark *mark )
{
   const int64_t        now    = ( int64_t )time( NULL );
   const Saying         title  = IIF( daily, SAY_DAILY, SAY_QUESTION );
   const AdgExperience *drawn  = IIF( daily && askedCount >= BEFORE_DRAW, adg_draw( memory, now ), NULL );
   const AdgExperience *item   = IIF( drawn != NULL, drawn, findLate( memory, daily ) );
   xBool                urgent = item != NULL;
   uint64_t             id     = 0;

   if( item == NULL )
      item = adg_question( memory, now, daily );
   if( item != NULL && !urgent )
   {
      const AdgFact fact = adg_statement( memory, INT64_MAX, item ).fact;

      urgent = fact.planned || fact.answer == ADG_CONFLICT;
   }

   if( !urgent && askBack( to, memory, title, daily, F ) )
      id = OPEN_ID;
   else if( item != NULL )
   {
      id = item->id;
      putQuestion( to, memory, item, title, drawn != NULL, mark );
      noteAsked( to, memory, id, ADG_ASKED );
   }
   if( daily && id != 0 )
      askedCount = IIF( drawn != NULL, 0, askedCount + 1 );

   return id;
}

/* The question of this day is put once more, unless something was saved about it since. */
static xBool putAgain( Text *to, AdgMemory *memory, WebMark *mark )
{
   const AdgExperience *item = NULL;
   AdgStatement         one;

   if( askedId == OPEN_ID )
      return askBack( to, memory, SAY_DAILY, T, T );

   while( ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL && item->id != askedId )
      ;
   if( item == NULL )
      return F;
   one = adg_statement( memory, INT64_MAX, item );
   if( one.saved >= one.askedAt )
      return F;
   putQuestion( to, memory, item, SAY_DAILY, askedCount == 0, mark );

   return T;
}

/* The answer to a request for a question. */
static xBool nextQuestion( Text *answer, WebMark *mark )
{
   AdgMemory *memory = openMemory( answer );

   if( memory == NULL )
      return F;

   if( putNext( answer, memory, F, mark ) == 0 )
   {
      dropPending();
      putText( answer, say( SAY_NO_QUESTION ) );
   }
   adg_close( memory );

   return T;
}

/* T is returned when something happens, begins or has to be done on the given day. What takes a week or a month is
 * brought up only on its first day.
 */
static xBool isForDay( const AdgExperience *item, int64_t day )
{
   int64_t next;

   if( !isDated( item ) )
      return item->positive && isYearly( item, day, &next ) && next == day;
   if( adg_is_event( item ) )
      return item->positive && item->begins == day;

   return ( *item->from != 0 && item->begins == day ) || ( *item->until != 0 && item->ends == day );
}

/* What is for today is put in one reminder, and the name of the person who has said it when it was not the user. What
 * was said only today needs none, nor does what the user has said something about today. Passwords are only counted.
 * F is returned when there is nothing.
 */
static xBool putReminder( Text *to, const AdgMemory *memory )
{
   const int64_t        today  = todayOf();
   const AdgExperience *item   = NULL;
   Text                 lines  = { NULL, 0, 0 };
   Sentence             only   = NO_SENTENCE;
   size_t               hidden = 0;
   int                  put    = 0;

   while( ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
   {
      const AdgExperience *other = NULL;
      AdgExperience        said  = *item;
      AdgStatement        *all;
      size_t               count;
      size_t               at    = 0;
      xBool                own   = F;
      xBool                due;

      if( item->said >= today || !isForDay( item, today ) || isAvoided( MANNER_REMINDERS, item->subject ) ||
          isAvoided( MANNER_REMINDERS, item->relation ) || isAvoided( MANNER_REMINDERS, item->object ) )
         continue;
      all = adg_answers_on( memory, today, today, item->subject, item->relation, item->object, &count );
      if( all == NULL )
         exit( 1 );
      while( at < count && !adg_belongs( memory, item, all[ at ].first ) )
         ++at;
      while( ( other = adg_find( memory, other, item->subject, item->relation, item->object ) ) != NULL )
         if( isForDay( other, today ) && adg_belongs( memory, other, item ) )
         {
            at  = IIF( other->id < item->id, count, at ); /* it is there already */
            own = own || strcmp( other->source, ADG_USER ) == 0;
         }
      due = at < count && adg_day_of( all[ at ].saved ) < today &&
            item->positive == ( all[ at ].fact.answer != ADG_NO );
      if( due && isHidden( memory, item, F ) )
         ++hidden;
      else if( due )
      {
         if( adg_is_event( item ) )
         {
            said.from  = "";
            said.until = "";
         }
         putText( &lines, "\n• " );
         putStated( &lines, memory, &said, T, T );
         if( adg_is_event( item ) && *item->object == 0 )
         {
            putText( &lines, " " );
            putText( &lines, say( SAY_TODAY ) );
         }
         if( !putDoubt( &lines, &all[ at ].fact ) && !own )
         {
            putText( &lines, " (" );
            putText( &lines, item->source );
            putText( &lines, ")" );
         }
         sentenceFree( &only );
         only          = sentenceOf( item );
         only.positive = item->positive;
         ++put;
      }
      free( all );
   }
   if( put + hidden > 0 )
      putText( to, say( SAY_REMINDER ) );
   if( put > 0 )
   {
      putText( to, IIF( put == 1, " ", "" ) );
      putText( to, IIF( put == 1, lines.data + strlen( "\n• " ), lines.data ) );
      putText( to, IIF( put == 1, ".", "" ) );
   }
   if( hidden > 0 )
   {
      putText( to, "\n" );
      putFormat( to, say( SAY_HIDDEN ), hidden );
   }
   free( lines.data );

   /* A single matter can be confirmed, called off or corrected at once: nie, jutro. */
   if( put == 1 )
      shown = only;
   else
      sentenceFree( &only );

   return put + hidden > 0;
}

/* ---------------------------------------------------------------------------------------------
   Answers to the messages of the user
   --------------------------------------------------------------------------------------------- */

/* An answer to the question that waits. When nothing waits, it is about the last answer. It is
 * brief when it has no other words than yes or no.
 */
static xBool takeReply( Text *answer, AdgMemory *memory, Reply said, xBool brief, WebMark *mark )
{
   const uint64_t id = questionId;
   Sentence       draft;
   Sentence       wrong;
   xBool          saved = T;

   if( unsettled.text == NULL )
   {
      unsettled = shown;
      shown     = ( Sentence )NO_SENTENCE;

      /* "Nie" after "Nie: Ala nie lubi kawy" can mean both, and "nie, nie lubi" cannot. */
      if( !unsettled.positive && brief )
      {
         putAsking( answer, &unsettled, SAY_TRUE, NULL );
         unsettled.positive = T;
         return T;
      }
   }

   if( unsettled.wait == WAIT_DRAFT && said == REPLY_YES )
   {
      draft     = unsettled;
      wrong     = replaced;
      unsettled = ( Sentence )NO_SENTENCE;
      replaced  = ( Sentence )NO_SENTENCE;
      dropPending();
      saved = IIF( wrong.text != NULL, putRight( answer, memory, &wrong, &draft, mark ),
                   saveStatement( answer, memory, ADG_HEARD, &draft, mark ) );
      sentenceFree( &draft );
      sentenceFree( &wrong );
      return saved;
   }
   if( unsettled.wait == WAIT_DRAFT )
   {
      dropPending();
      putText( answer, say( SAY_NOT_SAVED ) );
      return T;
   }

   if( said == REPLY_UNSURE || said == REPLY_LATER || said == REPLY_NEVER )
   {
      char *text = openText;

      openText = NULL;
      dropPending();
      putText( answer, say( IIF( said == REPLY_LATER, SAY_LATER, IIF( said == REPLY_NEVER, SAY_NEVER,
                                 IIF( text != NULL, SAY_FINE, SAY_UNSURE ) ) ) ) );
      if( id != 0 )
         noteAsked( answer, memory, id, IIF( said == REPLY_LATER, ADG_LATER,
                                             IIF( said == REPLY_NEVER, ADG_NEVER, ADG_UNSURE ) ) );
      if( text != NULL )
         noteBack( answer, text, said );
      free( text );
      return T;
   }

   /* The same matter can be open also without a day or for another one. */
   if( said == REPLY_YES && unsettled.done && closeTasks( answer, memory, readyWords[ 0 ], NULL, &saved ) )
      return saved;

   return settle( answer, memory, said == REPLY_YES, mark );
}

/* The sentence is shown with its parts divided, and it is saved after yes. */
static void offerDraft( Text *answer, Sentence draft, Sentence instead )
{
   const AdgExperience key = keyOf( &draft );

   dropPending();
   draft.form = FORM_STATEMENT;
   draft.wait = WAIT_DRAFT;
   unsettled  = draft;
   replaced   = instead;
   putText( answer, say( IIF( instead.text != NULL, SAY_INSTEAD, SAY_SAVE ) ) );
   putParts( answer, " | ", &key, draft.positive, T );
   putText( answer, say( SAY_YES_NO ) );
}

/* "W piątek" after the question "Kiedy Ala wraca?" is only a time, and so is "nie, w sobotę" after "Ala wraca
 * w piątek".
 */
static xBool takeWhen( Text *answer, const char *text, Sentence *from, xBool instead )
{
   char     *copy = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   Sentence  when = NO_SENTENCE;
   Sentence  none = NO_SENTENCE;
   Sentence  old;
   Sentence  draft;
   Word      words[ WORDS ];
   int       count;
   xBool     taken = from->text != NULL && from->relation != NULL && from->subject != NULL &&
                 from->wait != WAIT_DRAFT && strcmp( from->relation, ADG_SAME ) != 0 &&
                 ( instead || from->form == FORM_WHEN );

   cutEnd( copy );
   count = cutWords( copy, words );
   if( taken && count > 0 )
   {
      cutCommas( words, count );
      taken = takeTimes( words, &count, IIF( isPast( from->relation ), -1, 0 ), &when ) == SAYINGS && count == 0;
   }
   free( copy );
   if( !taken || !isTimed( &when ) )
      return F;

   draft = copySentence( from );
   if( draft.object == NULL )
   {
      sentenceFree( &draft );
      draft = makeSentence( from->subject, from->relation, "" );
      strcpy( draft.with, from->with );
   }
   draft.positive = from->positive;
   strcpy( draft.from, when.from );
   strcpy( draft.until, when.until );
   old   = *from;
   *from = ( Sentence )NO_SENTENCE;
   if( !instead )
      sentenceFree( &old );
   offerDraft( answer, draft, IIF( instead, old, none ) );

   return T;
}

/* "Z Kasią" after the question "Z kim byłam w kinie?" says with whom, and so does "nie, z Kasią" after "Ja byłam w
 * kinie z Anną".
 */
static xBool takePerson( Text *answer, const char *text, Sentence *from, xBool instead )
{
   char     *copy  = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   xBool     taken = from->text != NULL && from->relation != NULL && from->subject != NULL &&
                 from->wait != WAIT_DRAFT && IIF( instead, *from->with != 0, from->form == FORM_WITH );
   Word      words[ WORDS ];
   char      with[ WITH_BYTES ];
   char     *room  = with;
   int       count;
   Sentence  old;
   Sentence  none  = NO_SENTENCE;
   Sentence  draft;

   cutEnd( copy );
   count = cutWords( copy, words );
   taken = taken && count > 1 && strlen( text ) < sizeof( with ) && isOf( &words[ 0 ], withWords ) &&
           !isOf( &words[ count - 1 ], andWords );
   for( int i = 1; i < count && taken; ++i )
      taken = isCompany( &words[ i ] ) || isOf( &words[ i ], andWords );
   if( taken )
   {
      makeSmall( words[ 0 ].text );
      joinWords( &room, words, 0, count );
      old   = *from;
      *from = ( Sentence )NO_SENTENCE;
      draft = makeSentence( old.subject, old.relation, IIF( old.object != NULL, old.object, with ) );
      strcpy( draft.from, old.from );
      strcpy( draft.until, old.until );
      strcpy( draft.with, IIF( old.object != NULL, with, "" ) );
      draft.positive = old.positive;
      if( !instead )
         sentenceFree( &old );
      offerDraft( answer, draft, IIF( instead, old, none ) );
   }
   free( copy );

   return taken;
}

/* "Nie, w czwartki" after "Ja gram w tenisa w środy" says on which days it is instead of the others. NULL is returned
 * when the part or the object has no such time. Otherwise the whole new object has to be freed.
 */
static char *moveDays( const char *object, const char *part )
{
   char  text[ 256 ];
   char  other[ 256 ];
   char  ignored[ REPEAT_BYTES ];
   char  days[ REPEAT_BYTES ];
   Word  words[ WORDS ];
   int   count;
   int   size;
   int   bits;
   Text  moved = { NULL, 0, 0 };
   xBool found = F;

   if( strlen( object ) >= sizeof( text ) || strlen( part ) >= sizeof( other ) )
      return NULL;
   count = cutWords( strcpy( other, part ), words );
   if( count < 1 )
      return NULL;
   makeSmall( words[ 0 ].text );
   if( readRepeat( words, count, 0, &bits, days ) != count )
      return NULL;
   count = cutWords( strcpy( text, object ), words );
   for( int i = 0; i < count; i += size )
   {
      size = IIF( found, 0, readRepeat( words, count, i, &bits, ignored ) );
      putText( &moved, IIF( i > 0, " ", "" ) );
      putText( &moved, IIF( size > 0, days, words[ i ].text ) );
      found = found || size > 0;
      size  = IIF( size > 0, size, 1 );
   }
   if( !found )
   {
      free( moved.data );
      return NULL;
   }

   return moved.data;
}

/* "W Krakowie" after the question "Gdzie mieszka Ala?" is the part that was missing, and "nie,
 * w Warszawie" after "Ala mieszka w Krakowie" is said instead of the object. The same words could
 * mean something else, so they are saved only after yes.
 */
static xBool takePart( Text *answer, const AdgMemory *memory, const char *text, Sentence *from, xBool instead )
{
   char    *copy  = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   char    *part  = grow( NULL, strlen( text ) + 2 );
   char    *room  = part;
   char    *moved = NULL;
   int      at    = 0;
   xBool    name  = F; /* nie, Piotr, after: Jan jest moim bratem */
   xBool    taken = from->text != NULL && from->form != FORM_WHEN && from->form != FORM_WITH && !hasComma( text );
   Word     words[ WORDS ];
   Sentence old;
   Sentence none = NO_SENTENCE;
   Sentence draft;
   int      count;

   cutEnd( copy );
   count = cutWords( copy, words );

   /* The beginning can be repeated from the question: "mieszka w Krakowie". */
   while( taken && at + 1 < count &&
          ( adg_compare_text( words[ at ].text, from->relation ) == 0 ||
            ( from->subject != NULL && adg_compare_text( words[ at ].text, from->subject ) == 0 ) ) )
      ++at;
   taken = taken && count > at && count - at <= 4;
   for( int i = at; i < count; ++i )
      taken = taken && !isVerb( memory, &words[ i ] );
   if( taken )
   {
      if( isOf( &words[ at ], closedWords ) )
         makeSmall( words[ at ].text );
      joinWords( &room, words, at, count );
   }
   taken = taken && !isOneOf( text, yesWords ) && !isOneOf( text, noWords );
   if( taken && instead && from->object != NULL )
      moved = moveDays( from->object, part );
   if( instead )
      taken = taken && from->wait != WAIT_DRAFT && ( from->positive || from->slip != 0 ) &&
              strcmp( from->relation, ADG_SAME ) != 0 &&
              ( moved != NULL || ( isPlace( from->object ) == isPlace( part ) && !comesBack( part ) ) ) &&
              !isOneOf( text, fineWords );
   if( taken && instead && isCapital( part ) )
   {
      const AdgExperience key = keyOf( from );
      const char         *described, *called;

      name = isWho( &key, &described, &called ) && called == key.subject;
   }
   if( taken )
   {
      draft          = makeSentence( IIF( from->subject != NULL && !name, from->subject, part ), from->relation,
                                     IIF( from->object != NULL && ( name || !instead ), from->object,
                                          IIF( moved != NULL, moved, part ) ) );
      draft.positive = from->positive;
      strcpy( draft.from, from->from );
      strcpy( draft.until, from->until );
      strcpy( draft.with, from->with );
      old   = *from;
      *from = ( Sentence )NO_SENTENCE;
      if( !instead )
         sentenceFree( &old );
      offerDraft( answer, draft, IIF( instead, old, none ) );
   }
   free( copy );
   free( part );
   free( moved );

   return taken;
}

/* Another one is named at once: Jan; nie, Jan; Jan ma dyżur. So it is not so for every one, and Jan is saved like in
 * any other message. "Burek to pies" is only a new sentence, and then F is returned. So it is after "Jan ma dyżur",
 * because this sentence has still to be saved.
 */
static xBool nameAnother( Text *answer, AdgMemory *memory, const char *text, xBool *saved )
{
   const char *name    = text + strspn( text, ",: " );
   Sentence    general = copySentence( &unsettled );
   Sentence    one     = NO_SENTENCE;
   Text        draft   = { NULL, 0, 0 };
   const xBool whole   = understand( memory, name, NULL, F, &one ) == SAYINGS;
   const xBool same    = whole && name == text && one.form == FORM_STATEMENT && !one.guess && one.source == NULL &&
                         one.positive == missing.positive && adg_same( memory, one.object, general.object ) &&
                         isSameRelation( memory, one.relation, general.relation );
   const xBool taken   = !whole && isCapital( name ) && replyOf( memory, name, NULL ) == REPLY_NONE &&
                         takePart( &draft, memory, name, &missing, F );

   if( same || taken )
   {
      const AdgExperience key = keyOf( &general );

      *saved = keep( memory, ADG_DECIDED, &general, general.object, F ) != 0;
      putText( answer, say( IIF( *saved, SAY_SETTLED, SAY_MEMORY_SAVE ) ) );
      if( *saved )
      {
         const size_t start = answer->length + 1;

         putText( answer, " " );
         putSentence( answer, &key, F, F );
         putText( answer, "." );
         if( answer->data[ start ] == 'n' ) /* nie każdy, not every */
            answer->data[ start ] = 'N';
      }
   }
   if( taken )
   {
      putText( answer, "\n" );
      put( answer, draft.data, draft.length );
   }
   free( draft.data );
   sentenceFree( &general );
   sentenceFree( &one );

   return taken;
}

/* The reply to "Który lekarz ma dyżur?" says whether every one is meant, the one from the question or another one.
 * After "każdy" the rule is settled, and otherwise it is settled that it is not so for every one. Then the question is
 * answered again. F is returned when the message is something else.
 */
static xBool takeWhich( Text *answer, AdgMemory *memory, const char *message, xBool *saved, WebMark *mark )
{
   static const char *otherOnes[] = { "inny", "inna", "inne", "jeden", "jedna", "jedno", "nie", "another", "other",
                                      "one", "no", NULL };
   static const char *fillWords[] = { "tak", "to", "tylko", "yes", "only", "one", NULL };
   char              *copy        = memcpy( grow( NULL, strlen( message ) + 1 ), message, strlen( message ) + 1 );
   Word               words[ WORDS ];
   Word               own[ WORDS ];
   char               who[ 96 ];
   int                count;
   int                size;
   int                at          = 0;
   xBool              every, another;
   xBool              named;
   xBool              taken       = strchr( message, '?' ) == NULL;
   Sentence           general;
   Sentence           again;
   Sentence           one         = NO_SENTENCE;

   for( char *c = strpbrk( copy, ",.;!" ); c != NULL; c = strpbrk( c, ",.;!" ) )
      *c = ' ';
   count = cutWords( copy, words );
   while( at < count && isOf( &words[ at ], fillWords ) )
      ++at;
   if( taken && ( isOneOf( message, yesWords ) || ( count > 0 && at == count ) ) )
   {
      putWhich( answer, &unsettled, waiting.subject );
      free( copy );
      return T;
   }

   every   = at < count && ( isOf( &words[ at ], wholeWords ) || ( isOf( &words[ at ], noneWords ) &&
                                                                   beginsWith( unsettled.subject, noneWords ) ) );
   another = at < count && isOf( &words[ at ], otherOnes );
   if( another && at + 1 < count && isOf( &words[ at + 1 ], wholeWords ) ) /* nie każdy */
      ++at;
   at += every || another;
   cutText( who, sizeof( who ), waiting.subject, strlen( waiting.subject ) );
   size  = cutWords( who, own );
   named = !every;
   for( int i = 0; i < 2 && another && at < count && isOf( &words[ at ], fillWords ); ++i )
      ++at;
   for( int i = 0; i < size; ++i )
      named = named && at + i < count && isSameName( memory, words[ at + i ].text, own[ i ].text, F );
   if( named )
   {
      /* "Nie każdy, tylko Anna" is about her, and "nie Anna" is about another one. */
      another = another && isOf( &words[ at - 1 ], notWords ) && strchr( message, ',' ) == NULL;
      at     += size;
   }
   taken = taken && ( every || another || named );
   for( int i = at; i < count; ++i )
      taken = taken && ( isRepeated( memory, words[ i ].text, &unsettled ) || isOf( &words[ i ], fillWords ) ||
                         ( !another && waiting.object != NULL && isRepeated( memory, words[ i ].text, &waiting ) ) ||
                         ( !named && isOf( &words[ i ], otherOnes ) ) );
   free( copy );
   if( !taken )
      return nameAnother( answer, memory, IIF( another, message + strcspn( message, ",:" ), message ), saved );

   general   = unsettled;
   again     = waiting;
   unsettled = ( Sentence )NO_SENTENCE;
   waiting   = ( Sentence )NO_SENTENCE;
   dropPending();
   *saved = keep( memory, ADG_DECIDED, &general, general.object, every ) != 0;
   if( *saved && !every && !another )
   {
      one    = makeSentence( again.subject, IIF( isSameRelation( memory, again.relation, general.relation ),
                                                 again.relation, verbIn( general.relation ) ), general.object );
      *saved = keep( memory, ADG_DECIDED, &one, one.object, !beginsWith( general.subject, noneWords ) ) != 0;
      sentenceFree( &one );
   }
   putText( answer, say( IIF( *saved, SAY_SETTLED, SAY_MEMORY_SAVE ) ) );
   if( *saved )
   {
      putText( answer, "\n\n" );
      answerQuestion( answer, memory, &again, mark );
   }
   sentenceFree( &general );
   sentenceFree( &again );

   return T;
}

/* "Nie, Ala mieszka w Gdańsku" is said about a statement that was shown or asked about. When only
 * who, what or when is different, the old statement is denied and the new one confirmed, and both are
 * settled. The same statement is an answer with a whole sentence. F is returned when it is none of
 * these.
 */
static xBool takeCorrection( Text *answer, AdgMemory *memory, Sentence *about, const Sentence *sentence, Reply said,
                             xBool *saved, WebMark *mark )
{
   xBool subject, object;

   if( about->text == NULL || about->wait == WAIT_DRAFT || strcmp( about->relation, ADG_SAME ) == 0 ||
       sentence->form != FORM_STATEMENT || sentence->guess || sentence->source != NULL ||
       !adg_same( memory, about->relation, sentence->relation ) )
      return F;

   subject = adg_same( memory, about->subject, sentence->subject );
   object  = adg_same( memory, about->object, sentence->object );
   if( subject && object && isTimed( sentence ) && sentence->positive && said == REPLY_NO &&
       ( strcmp( sentence->from, about->from ) != 0 || strcmp( sentence->until, about->until ) != 0 ) )
   {
      *saved = putRight( answer, memory, about, sentence, mark );
      return T;
   }
   if( subject && object )
   {
      unsettled      = *about;
      unsettled.slip = 0;
      *about         = ( Sentence )NO_SENTENCE;
      *saved         = settle( answer, memory, sentence->positive, mark );
      return T;
   }
   if( said != REPLY_NO || !sentence->positive || subject == object )
      return F;

   *saved = putRight( answer, memory, about, sentence, mark );

   return T;
}

/* T is returned when there is an hour on the given day at which the program can remind by itself. */
static xBool canRemind( int64_t day )
{
   char    text[ ADG_DAY_BYTES ];
   int64_t begins;
   int64_t ends;

   adg_day_text( day, text );
   if( !adg_day( text, &begins, &ends ) )
      return F;
   for( int64_t when = begins; when <= ends; when += 30 * 60 )
      if( !isQuiet( ( time_t )when ) && isWanted( MANNER_REMINDERS, ( time_t )when ) )
         return T;

   return F;
}

/* What can be expected after a request to be reminded. Without a day it is asked about, when there is only one
 * matter.
 */
static void putPromise( Text *answer, const Sentence *matter )
{
   Saying  promise = SAY_REMIND_AGAIN;
   int64_t first;
   int64_t last;

   spanOf( matter, &first, &last );
   if( isTimed( matter ) && IIF( *matter->from != 0, first, last ) > todayOf() )
      promise = IIF( canRemind( IIF( *matter->from != 0, first, last ) ), SAY_REMIND_THEN, SAY_REMIND_OFF );
   else if( isTimed( matter ) && last <= todayOf() )
      promise = SAY_REMIND_TODAY;
   if( promise == SAY_REMIND_AGAIN && kept.text != NULL )
      askWhen( answer, &kept, SAY_REMIND_WHEN );
   else if( promise == SAY_REMIND_THEN )
   {
      putText( answer, "\n" );
      putHours( answer, promise );
   }
   else
   {
      putText( answer, "\n" );
      putText( answer, say( promise ) );
   }
}

/* T is returned for a text that asks about something, also when it is not understood. */
static xBool isAsking( const char *text )
{
   char       *copy   = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   const xBool marked = cutEnd( copy );
   Word        words[ WORDS ];
   const int   count = cutWords( copy, words );
   const int   at    = IIF( count > 1 && isOf( &words[ 0 ], startWords ), 1, 0 );
   const xBool asks  = count > 0 && beginsAsking( words + at, count - at );

   free( copy );

   return marked || asks;
}

/* The answer to a message is put in answer. F is returned when the memory cannot
 * be opened or saved, and then the reason is put there.
 */
static xBool reply( const char *message, Text *answer, WebMark *mark )
{
   const xBool waits    = unsettled.text != NULL;
   const xBool back     = openText != NULL;                 /* a question of the user was asked back */
   const xBool closes   = IIF( waits, unsettled.done, !back ); /* what is done now can be what was brought up */
   Sentence   *brought  = IIF( waits, &unsettled, &shown );
   Sentence   *last     = IIF( waits || shown.text != NULL, brought, &kept );
   Sentence    sentence = NO_SENTENCE;
   Sentence    about    = NO_SENTENCE;
   char       *begun    = NULL;
   Text        half     = { NULL, 0, 0 };
   xBool       saved    = T;
   xBool       pointed;
   char        verb[ 256 ];
   const char *text;
   Reply       said;
   Saying      problem;
   AdgMemory  *memory;

   *mark   = WEB_MARK_NONE;
   replied = F;
   if( isOneOf( message, remindAsks ) )
      message = "co na dziś";
   if( isOneOf( message, askMeWords ) )
      return nextQuestion( answer, mark );
   if( isOneOf( message, knowWords ) )
      return listStatements( answer, mark );
   if( isOneOf( message, openAsks ) )
      return listOpen( answer );
   if( isOneOf( message, helloWords ) || isOneOf( message, fineWords ) )
   {
      replied = isOneOf( message, fineWords );
      putText( answer, say( IIF( replied, SAY_FINE, SAY_HELLO ) ) );
      dropPending();
      return T;
   }

   memory = openMemory( answer );
   if( memory == NULL )
      return F;

   if( isOneOf( message, sourceAsks ) )
   {
      const xBool again = shortened != NULL && understand( memory, shortened, NULL, F, &sentence ) == SAYINGS &&
                          sentence.form != FORM_STATEMENT;

      replied = waits || shown.text != NULL;
      brief   = F;
      if( again )
      {
         dropPending();
         looking = T;
         answerQuestion( answer, memory, &sentence, mark );
         looking = F;
      }
      else if( replied )
         putState( answer, memory, last, mark );
      if( answer->length == 0 )
         putText( answer, say( IIF( isWanted( MANNER_SHORT, time( NULL ) ), SAY_ALL_RECORDS, SAY_SOURCES ) ) );
      sentenceFree( &sentence );
      adg_close( memory );
      return T;
   }

   if( waits && unsettled.wait == WAIT_WHICH && takeWhich( answer, memory, message, &saved, mark ) )
   {
      replied = T;
      adg_close( memory );
      return saved;
   }

   said = replyOf( memory, message, IIF( brought->text != NULL && brought->wait != WAIT_WHICH, brought, NULL ) );

   /* After "zrobione" the matter that was asked about or shown is done, and a plan has come true. */
   if( said == REPLY_NONE && brought->text != NULL && ( !waits || unsettled.wait == WAIT_ANSWER ) &&
       isOneOf( message, readyWords ) )
   {
      brought->done = isMatter( memory, brought );
      if( brought->done || ( waits && isTimed( brought ) ) )
         said = REPLY_YES;
      else if( !waits && isBegun() )
         said = REPLY_LATER;
   }
   if( said != REPLY_NONE && ( waits || IIF( said == REPLY_YES || said == REPLY_NO, shown.text, openText ) != NULL ) )
   {
      replied = T;
      saved   = takeReply( answer, memory, said, replyOf( memory, message, NULL ) != REPLY_NONE, mark );
      adg_close( memory );
      return saved;
   }
   if( said > REPLY_NO || ( said != REPLY_NONE && ( kept.text != NULL || isBegun() ) ) )
   {
      replied = T;
      putText( answer, say( IIF( said == REPLY_NO, IIF( kept.text != NULL, SAY_WRONG, SAY_CHANGED ),
                                 IIF( said == REPLY_NEVER, SAY_NOT_ASKING, SAY_FINE ) ) ) );
      adg_close( memory );
      return T;
   }

   if( halfDone != NULL )
   {
      putText( &half, message );
      putText( &half, " " );
      putText( &half, halfDone );
   }
   begun      = unfinished;
   unfinished = NULL;
   pointed    = begun != NULL && pointsAt( message, begun, verb, sizeof( verb ) );
   text       = IIF( pointed, begun, afterReply( message, &said ) );
   problem    = understand( memory, text, IIF( pointed, verb, NULL ), F, &sentence );

   if( problem == SAYINGS )
   {
      const char *sought = IIF( waits, unsettled.relation, missing.relation );

      replied = back && sought != NULL && sentence.form == FORM_STATEMENT &&
                isSameVerb( memory, sought, sentence.relation );
      about   = *last;
      *last   = ( Sentence )NO_SENTENCE;
      dropPending();
      if( said != REPLY_NONE && takeCorrection( answer, memory, &about, &sentence, said, &saved, mark ) )
         replied = T;
      else if( sentence.form == FORM_STATEMENT )
      {
         saved = saveStatement( answer, memory, IIF( sentence.guess, ADG_ASSUMED, ADG_HEARD ), &sentence, mark );
         if( saved && sentence.positive && unsettled.text == NULL && !isDuty( memory, &( AdgExperience ){
                                                                        .relation = sentence.relation,
                                                                        .object   = sentence.object } ) )
            replied = ( closeTasks( answer, memory, text, &sentence, &saved ) && closes ) || replied;
         if( saved && unsettled.text == NULL )
            closePlans( answer, memory, &sentence );
         if( saved && isReminder( text ) )
            putPromise( answer, &sentence );
      }
      else
      {
         answerQuestion( answer, memory, &sentence, mark );
         if( canBeTold() )
            keepOpen( answer, memory, &sentence, text );
         if( brief && shortened == NULL )
            shortened = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
      }
   }
   else if( isAsking( text ) )
   {
      Text note = { NULL, 0, 0 };

      dropPending();
      if( !putGuess( answer, &note, memory, text, mark ) )
         putText( answer, say( problem ) );
      if( note.data != NULL )
         put( answer, note.data, note.length );
      free( note.data );
   }
   else if( ( problem == SAY_NO_VERB || problem == SAY_NOT_UNDERSTOOD ) &&
            ( ( said == REPLY_NO && ( takeWhen( answer, text, last, T ) || takePerson( answer, text, last, T ) ||
                                      takePart( answer, memory, text, last, T ) ) ) ||
              takeWhen( answer, text, &missing, missing.done ) || takePerson( answer, text, &missing, F ) ||
              takePart( answer, memory, text, &missing, F ) ) )
      replied = T;
   else if( ( problem == SAY_NO_VERB || problem == SAY_NOT_UNDERSTOOD ) &&
            ( closeTasks( answer, memory, text, NULL, &saved ) ||
              ( half.data != NULL && closeTasks( answer, memory, half.data, NULL, &saved ) ) ) )
      replied = closes;
   else
   {
      replied = back;
      putText( answer, say( problem ) );

      /* A question of the program is not lost when something else is not understood. */
      if( waits && ( unsettled.wait == WAIT_ANSWER || unsettled.wait == WAIT_WHICH ) && problem != SAY_NO_VERB )
      {
         putText( answer, "\n\n" );
         if( unsettled.wait == WAIT_WHICH )
            putWhich( answer, &unsettled, waiting.subject );
         else
            putText( answer, say( SAY_WAITING ) );
         replied = T;
      }
      else
         dropPending();
      if( problem == SAY_NO_VERB )
         unfinished = memcpy( grow( NULL, strlen( text ) + 1 ), text, strlen( text ) + 1 );
   }

   free( begun );
   free( half.data );
   sentenceFree( &about );
   sentenceFree( &sentence );
   adg_close( memory );

   return saved;
}

/* ---------------------------------------------------------------------------------------------
   The page of the memory, where every record can be corrected or deleted
   --------------------------------------------------------------------------------------------- */

/* The records are shown with the newest at the top. An error is shown over them,
 * or their number when there is none.
 */
static void showMemory( const char *error )
{
   typedef char Id[ 24 ];

   Text                 note   = { NULL, 0, 0 };
   AdgMemory           *memory = openMemory( &note );
   const AdgExperience *item   = NULL;
   size_t               count  = 0;
   size_t               at;
   Id                  *numbers;
   const char         **ids;
   Text                *texts;
   const char         **shown;

   while( memory != NULL && ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
      ++count;

   numbers = grow( NULL, ( count + 1 ) * sizeof( Id ) );
   ids     = grow( NULL, ( count + 1 ) * sizeof( char * ) );
   texts   = grow( NULL, ( count + 1 ) * sizeof( Text ) );
   shown   = grow( NULL, ( count + 1 ) * sizeof( char * ) );
   at      = count;
   while( memory != NULL && ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
   {
      --at;
      texts[ at ] = ( Text ){ NULL, 0, 0 };
      putRecord( &texts[ at ], item );
      snprintf( numbers[ at ], sizeof( Id ), "%" PRIu64, item->id );
      ids[ at ]   = numbers[ at ];
      shown[ at ] = texts[ at ].data;
   }

   if( memory != NULL && error != NULL )
      putText( &note, error );
   else if( memory != NULL )
      putFormat( &note, say( SAY_RECORDS ), count );
   WebControlSetText( memoryLabel, note.data );
   WebListSet( memoryList, ids, shown, ( int )count );

   for( size_t i = 0; i < count; ++i )
      free( texts[ i ].data );
   free( texts );
   free( shown );
   free( ids );
   free( numbers );
   free( note.data );
   adg_close( memory );
}

static void correctRecord( WebControl *control, const char *id, const char *text, void *cargo )
{
   Text             error    = { NULL, 0, 0 };
   AdgMemory       *memory   = openMemory( &error );
   Sentence         sentence = NO_SENTENCE;
   const AdgDetails details  = { sentence.from, sentence.until, sentence.with, NULL };
   Saying           problem  = SAYINGS;

   UNUSED( control );
   UNUSED( cargo );
   if( memory != NULL && ( understand( memory, text, NULL, T, &sentence ) != SAYINGS ||
                           sentence.form != FORM_STATEMENT || sentence.guess || sentence.source != NULL ) )
      problem = SAY_RECORD_CORRECT;
   else if( memory != NULL && !adg_correct_details( memory, strtoull( id, NULL, 10 ), sentence.positive,
                                                    sentence.subject, sentence.relation, sentence.object, &details ) )
      problem = SAY_MEMORY_SAVE;

   sentenceFree( &sentence );
   adg_close( memory );
   free( error.data );
   showMemory( IIF( problem != SAYINGS, say( problem ), NULL ) );
}

/* The records with the given numbers are deleted from the memory. What was written stays in the chats, and it is told
 * in which ones. F is returned when they cannot be deleted.
 */
static xBool forget( AdgMemory *memory, const uint64_t *ids, size_t count, Text *note )
{
   const AdgExperience *item = NULL;
   char                 titles[ EXAMPLES ][ TITLE_BYTES + 1 ];
   size_t               put  = 0;
   size_t               gone = 0;

   while( ( item = adg_find( memory, item, NULL, NULL, NULL ) ) != NULL )
   {
      char  title[ TITLE_BYTES + 1 ];
      xBool again = T;

      for( size_t i = 0; i < count && again; ++i )
         again = item->id != ids[ i ];
      if( again || put == EXAMPLES || !findTitle( item->chat, title ) )
         continue;
      for( size_t i = 0; i < put && !again; ++i )
         again = strcmp( title, titles[ i ] ) == 0;
      if( !again )
         strcpy( titles[ put++ ], title );
   }
   while( gone < count && adg_forget( memory, ids[ gone ] ) )
   {
      if( kept.slip == ids[ gone ] )
         sentenceFree( &kept );
      ++gone;
   }
   for( size_t i = 0; i < put && gone == count; ++i )
   {
      putText( note, IIF( i == 0, say( SAY_DELETED ), "; " ) );
      putText( note, titles[ i ] );
   }

   return gone == count;
}

static void deleteRecord( WebControl *control, const char *id, void *cargo )
{
   Text           note   = { NULL, 0, 0 };
   AdgMemory     *memory = openMemory( &note );
   const uint64_t number = strtoull( id, NULL, 10 );
   const xBool    done   = memory != NULL && forget( memory, &number, 1, &note );

   UNUSED( control );
   UNUSED( cargo );
   adg_close( memory );
   showMemory( IIF( done || memory == NULL, note.data, say( SAY_RECORD_DELETE ) ) );
   free( note.data );
}

/* ---------------------------------------------------------------------------------------------
   The page of the profile, where everything about the user can be deleted
   --------------------------------------------------------------------------------------------- */

#define LINE_BYTES 32

/* A line is known by the number of its first record. In a habit that is only seen the day of the week is needed too. */
static void idOf( const Line *line, char id[ LINE_BYTES ] )
{
   if( line->seen != NULL )
      snprintf( id, LINE_BYTES, "h%d.%" PRIu64, line->seen->weekday, line->seen->item->id );
   else
      snprintf( id, LINE_BYTES, "s%" PRIu64, line->one.first->id );
}

/* The chosen part of the profile is shown, or all of it. A note is put before the number of the lines. The profile is
 * counted only when it is going to be seen.
 */
static void showProfile( const char *note )
{
   const int    chosen = WebControlGetNumber( profileCombo ) - 2;
   Text         text   = { NULL, 0, 0 };
   AdgMemory   *memory = openMemory( &text );
   Profile      found  = { 0 };
   size_t       count  = 0;
   char         names[ PARTS + 1 ][ 64 ];
   const char  *items[ PARTS + 1 ];
   char       ( *numbers )[ LINE_BYTES ];
   const char **ids;
   const char **shownTexts;
   Text        *texts;

   if( memory != NULL )
      found = findProfile( memory );
   numbers    = grow( NULL, ( found.count + 1 ) * sizeof( *numbers ) );
   ids        = grow( NULL, ( found.count + 1 ) * sizeof( *ids ) );
   shownTexts = grow( NULL, ( found.count + 1 ) * sizeof( *shownTexts ) );
   texts      = grow( NULL, ( found.count + 1 ) * sizeof( *texts ) );
   for( size_t i = 0; i < found.count; ++i )
   {
      const Line *line = &found.lines[ i ];
      Text        row  = { NULL, 0, 0 };

      if( chosen >= 0 && line->part != ( Part )chosen )
         continue;
      texts[ count ] = ( Text ){ NULL, 0, 0 };
      if( chosen < 0 )
      {
         putText( &texts[ count ], say( partNames[ line->part ] ) );
         putText( &texts[ count ], ": " );
      }
      putLine( &row, memory, line );
      putText( &texts[ count ], row.data + strlen( "\n• " ) );
      free( row.data );
      idOf( line, numbers[ count ] );
      ids[ count ]        = numbers[ count ];
      shownTexts[ count ] = texts[ count ].data;
      ++count;
   }

   for( int i = 0; i <= PARTS; ++i )
   {
      snprintf( names[ i ], sizeof( names[ i ] ), "%s (%zu)", say( IIF( i == 0, SAY_PROFILE_ALL, partNames[ i - 1 ] ) ),
                IIF( i == 0, found.count, found.counts[ i - 1 ] ) );
      items[ i ] = names[ i ];
   }
   WebControlSetItems( profileCombo, items, PARTS + 1 );
   if( memory != NULL && note != NULL )
      putText( &text, note );
   else if( memory != NULL )
   {
      putFormat( &text, say( SAY_STATEMENTS ), count );
      putText( &text, "." );
      putText( &text, say( SAY_PROFILE_DELETE ) );
      if( found.hidden > 0 )
      {
         putText( &text, " " );
         putFormat( &text, say( SAY_HIDDEN ), found.hidden );
      }
   }
   WebControlSetText( profileLabel, text.data );
   WebListSet( profileList, ids, shownTexts, ( int )count );

   for( size_t i = 0; i < count; ++i )
      free( texts[ i ].data );
   free( texts );
   free( shownTexts );
   free( ids );
   free( numbers );
   free( text.data );
   freeProfile( &found );
   adg_close( memory );
}

static void partChosen( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   showProfile( NULL );
}

/* All the records of the statement are deleted. A habit that is only seen has no record of its own, so it is noted that
 * it is not one.
 */
static void deleteLine( WebControl *control, const char *id, void *cargo )
{
   Text      note   = { NULL, 0, 0 };
   AdgMemory *memory = openMemory( &note );
   Profile   found  = { 0 };
   xBool     done   = F;

   UNUSED( control );
   UNUSED( cargo );
   if( memory != NULL )
      found = findProfile( memory );
   for( size_t i = 0; i < found.count && !done; ++i )
   {
      const Line          *line = &found.lines[ i ];
      const AdgExperience *item = NULL;
      uint64_t            *ids;
      size_t               count = 0;
      char                 own[ LINE_BYTES ];

      idOf( line, own );
      if( strcmp( own, id ) != 0 )
         continue;
      if( line->seen != NULL )
      {
         Sentence habit = habitSentence( line->seen );

         done = adg_remember( memory, ADG_DECIDED, 0, ( int64_t )time( NULL ), ADG_USER, habit.subject, habit.relation,
                              habit.object ) != 0;
         putText( &note, IIF( done, say( SAY_NOT_HABIT ), "" ) );
         sentenceFree( &habit );
         break;
      }
      ids = grow( NULL, ( line->one.count + 1 ) * sizeof( *ids ) );
      while( count < line->one.count &&
             ( item = adg_find( memory, item, line->one.first->subject, line->one.first->relation,
                                line->one.first->object ) ) != NULL )
         if( adg_belongs( memory, item, line->one.first ) )
            ids[ count++ ] = item->id;
      done = forget( memory, ids, count, &note );
      free( ids );
      break;
   }
   freeProfile( &found );
   adg_close( memory );
   showProfile( IIF( done || memory == NULL, note.data, say( SAY_RECORD_DELETE ) ) );
   showMemory( NULL );
   free( note.data );
}

/* ---------------------------------------------------------------------------------------------
   The chats are managed from the side bar
   --------------------------------------------------------------------------------------------- */

/* Called when a message is sent. The message and the answer are added to the chat
 * together, and neither of them when the memory cannot be used.
 */
static void asked( WebControl *control, void *cargo )
{
   const char *message = WebControlGetValue( control );
   Text        answer  = { NULL, 0, 0 };
   WebMark     mark;

   UNUSED( cargo );
   touched = time( NULL );
   WebChatAdd( chatView, WEB_ROLE_USER, message );
   if( !reply( message, &answer, &mark ) )
      showError( answer.data );
   else
   {
      WebChatSetMark( chatView, WebChatAdd( chatView, WEB_ROLE_ASSISTANT, answer.data ), mark );

      /* What the program has said by itself is kept in the chat only when the message was about it. */
      if( isBegun() )
      {
         if( !replied )
            chatClear( &chat );
         askedId = 0;
         changed = T;
         saveSettings();
      }

      chatAdd( &chat, T, WEB_MARK_NONE, message, strlen( message ) );
      chatAdd( &chat, F, mark, answer.data, answer.length );
      if( !save() )
         showError( say( SAY_CHAT_SAVE ) );
      showList();
      showMemory( NULL );
   }

   free( answer.data );
}

/* T is returned when the window is in front and a key or the mouse was used a moment ago. Nothing else than
 * the time of it is read.
 */
static xBool isInUse( void )
{
#if defined( _WIN32 )
   LASTINPUTINFO last    = { .cbSize = sizeof( last ) };
   DWORD         process = 0;

   GetWindowThreadProcessId( GetForegroundWindow(), &process );

   return process == GetCurrentProcessId() && GetLastInputInfo( &last ) &&
          GetTickCount() - last.dwTime < IN_USE * 1000;
#else
   return F;
#endif
}

/* The program begins a chat by itself with one matter: first with what it has to remind of on this day, and
 * the next time with the question of the day. With again this question is put once more when nothing was
 * written after it. An open chat is left in the list. F is returned when there is nothing to say, and then
 * the open chat stays as it is.
 */
static xBool begin( xBool again )
{
   char       today[ ADG_DAY_BYTES ];
   Text       text   = { NULL, 0, 0 };
   WebMark    mark   = WEB_MARK_NONE;
   xBool      begun  = F;
   AdgMemory *memory = openMemory( &text );
   Pending    before;

   /* The silence that the user wants is read together with the memory. */
   if( memory == NULL || isQuiet( time( NULL ) ) )
   {
      adg_close( memory );
      free( text.data );
      return F;
   }

   before = takePending();
   adg_day_text( todayOf(), today );
   if( strcmp( remindedDay, today ) != 0 && isWanted( MANNER_REMINDERS, time( NULL ) ) )
   {
      begun = putReminder( &text, memory );
      strcpy( remindedDay, today );
      changed = T;
   }
   if( !begun && !isWanted( MANNER_QUESTIONS, time( NULL ) ) )
      ;
   else if( !begun && strcmp( askedDay, today ) != 0 )
   {
      const uint64_t id = putNext( &text, memory, T, &mark );

      begun = id != 0;
      if( begun )
      {
         strcpy( askedDay, today );
         askedId = id;
         changed = T;
      }
   }
   else if( !begun && again && askedId != 0 )
      begun = putAgain( &text, memory, &mark );
   adg_close( memory );

   if( begun )
   {
      freePending( &before );
      if( chat.count > 0 )
      {
         chatClear( &chat );
         *current = 0;
         showChat();
         WebControlSetValue( list, current );
      }
      strcpy( begunDay, today );
      chatAdd( &chat, F, mark, text.data, text.length );
      WebChatSetMark( chatView, WebChatAdd( chatView, WEB_ROLE_ASSISTANT, text.data ), mark );
   }
   else
      putPending( &before );
   free( text.data );
   saveSettings();

   return begun;
}

/* The window can be open for days, so it is looked every minute whether the program has something to say. It never
 * interrupts: it waits until the open chat has been silent for an hour, and as long as the window is in use. What
 * it has said stays until the next day, so there are never two matters at once.
 */
static void lookAround( void )
{
   static time_t looked = 0;
   static time_t pause  = 0;
   const time_t  now    = time( NULL );
   char          today[ ADG_DAY_BYTES ];

   if( now >= looked && now - looked < pause )
      return;
   looked = now;
   pause  = LOOK_AROUND;
   adg_day_text( todayOf(), today );
   if( isQuiet( now ) || ( isBegun() && strcmp( begunDay, today ) == 0 ) ||
       ( chat.count > 1 && now >= touched && now - touched < SILENCE ) || ( chat.count > 0 && isInUse() ) )
      return;
   if( !begin( F ) )
      pause = SILENCE;
}

static void newChat( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   chatClear( &chat );
   dropPending();
   *current = 0;
   touched  = time( NULL );
   showChat();
   begin( T );
   WebControlSetValue( list, current );
   WebControlFocus( chatView );
}

static void openChat( WebControl *control, void *cargo )
{
   const char *id   = WebControlGetValue( control );
   Chat        read = { NULL, NULL, 0, 0 };

   UNUSED( cargo );
   touched = time( NULL );
   if( readChat( id, &read ) )
   {
      chatClear( &chat );
      dropPending();
      chat = read;
      snprintf( current, sizeof( current ), "%s", id );
      showChat();
   }
   else
      showError( say( SAY_CHAT_LOAD ) );

   WebControlSetValue( list, current );
}

static void deleteChat( WebControl *control, const char *id, void *cargo )
{
   char path[ PATH_BYTES ];
   char temporary[ PATH_BYTES + 4 ];

   if( !validId( id ) )
      return;

   pathOf( id, path );
   if( remove( path ) != 0 )
      showError( say( SAY_CHAT_DELETE ) );
   else
   {
      /* A save that was interrupted leaves its temporary file. It is removed with
       * the chat.
       */
      snprintf( temporary, sizeof( temporary ), "%s.new", path );
      remove( temporary );

      if( strcmp( id, current ) == 0 )
         newChat( control, cargo );
   }

   showList();
}

/* Gives a chat a new name. The time of the file is kept, so the chat stays in
 * its place in the list.
 */
static void renameChat( WebControl *control, const char *id, const char *text, void *cargo )
{
   char           title[ TITLE_BYTES + 1 ];
   char           path[ PATH_BYTES ];
   Chat           read = { NULL, NULL, 0, 0 };
   struct stat    info;
   struct utimbuf times;
   xBool          known, done;

   UNUSED( control );
   UNUSED( cargo );
   if( !validId( id ) )
      return;

   cutText( title, sizeof( title ), text, strlen( text ) );
   pathOf( id, path );
   known = IIF( stat( path, &info ) == 0, T, F );
   done  = readChat( id, &read );
   if( done )
   {
      setTitle( &read, title, strlen( title ) );
      done = writeChat( id, &read );
   }

   chatClear( &read );
   if( done && known )
   {
      times.actime  = info.st_atime;
      times.modtime = info.st_mtime;
      utime( path, &times );
   }

   /* The open chat will be saved again with its next answer, so the new name is
    * needed here too.
    */
   if( done && strcmp( id, current ) == 0 )
      setTitle( &chat, title, strlen( title ) );

   if( !done )
      showError( say( SAY_CHAT_RENAME ) );

   showList();
}

/* ---------------------------------------------------------------------------------------------
   The settings are kept in a file with the theme, the language and the name, each in its own line
   --------------------------------------------------------------------------------------------- */

/* The name known to the system is used until another one is given.
 */
static void systemName( void )
{
#if defined( _WIN32 )
   wchar_t name[ USER_BYTES ];
   DWORD   length = GetEnvironmentVariableW( L"USERNAME", name, USER_BYTES );

   if( length == 0 || length >= USER_BYTES ||
       WideCharToMultiByte( CP_UTF8, 0, name, -1, userName, USER_BYTES, NULL, NULL ) == 0 )
      *userName = 0;
#else
   const char *name = getenv( "USER" );

   if( name != NULL )
      cutText( userName, sizeof( userName ), name, strlen( name ) );
#endif
}

static void loadSettings( void )
{
   long  size;
   char *data = readFile( settingsFile, &size );

   systemName();
   if( data == NULL )
      return;

   for( char *line = strtok( data, "\r\n" ); line != NULL; line = strtok( NULL, "\r\n" ) )
   {
      if( strncmp( line, "theme ", 6 ) == 0 )
         theme = ( WebTheme )atoi( line + 6 );
      else if( strncmp( line, "language ", 9 ) == 0 )
      {
         for( int i = 0; i < LANGUAGES; ++i )
            if( strcmp( line + 9, languageCodes[ i ] ) == 0 )
               language = i;
      }
      else if( strncmp( line, "asked ", 6 ) == 0 && strlen( line ) > 17 )
      {
         char *end;
         long  count;

         cutText( askedDay, sizeof( askedDay ), line + 6, 10 );
         askedId    = strtoull( line + 16, &end, 10 );
         count      = strtol( end, NULL, 10 );
         askedCount = IIF( count < 0 || count > BEFORE_DRAW, BEFORE_DRAW, ( int )count );
      }
      else if( strncmp( line, "reminded ", 9 ) == 0 )
         cutText( remindedDay, sizeof( remindedDay ), line + 9, strlen( line + 9 ) );
      else if( strncmp( line, "name ", 5 ) == 0 )
         cutText( userName, sizeof( userName ), line + 5, strlen( line + 5 ) );
   }

   if( theme != WEB_THEME_DARK && theme != WEB_THEME_SYSTEM )
      theme = WEB_THEME_LIGHT;

   free( data );
}

/* F is returned when the file cannot be written. */
static xBool saveSettings( void )
{
   FILE *file;
   char *temporary;

   if( !changed )
      return T;

   file = adg_temp_open( settingsFile, &temporary );
   if( file == NULL )
      return F;

   fprintf( file, "theme %d\nlanguage %s\nname %s\n", ( int )theme, languageCodes[ language ], userName );
   if( *askedDay != 0 )
      fprintf( file, "asked %s %" PRIu64 " %d\n", askedDay, askedId, askedCount );
   if( *remindedDay != 0 )
      fprintf( file, "reminded %s\n", remindedDay );
   if( !adg_temp_close( file, settingsFile, temporary ) )
      return F;

   changed = F;

   return T;
}

static void themeChosen( WebControl *control, void *cargo )
{
   UNUSED( cargo );
   theme   = ( WebTheme )( WebControlGetNumber( control ) - 1 );
   changed = T;
   WebWindowSetTheme( window, theme );
}

/* The memory from before the change of its format, see adg_open. */
static const char *copyFile( void )
{
   static char path[ sizeof( memoryFile ) + 2 ];

   snprintf( path, sizeof( path ), "%s.1", memoryFile );

   return path;
}

/* The copy of the memory is mentioned only when there is one. */
static void showCopy( void )
{
   FILE       *file  = adg_file_open( copyFile(), "rb" );
   const xBool found = file != NULL;

   if( found )
      fclose( file );
   WebControlSetVisible( copyLabel, found );
   WebControlSetVisible( copyButton, found );
}

static void deleteCopy( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   remove( copyFile() );
   showCopy();
}

static void showName( void )
{
   WebControlSetText( account, IIF( *userName != 0, userName, say( SAY_USER ) ) );
}

/* Shows all texts of the window in the chosen language. The chats are left as
 * they were written.
 */
static void showTexts( void )
{
   static const Saying library[ WEB_TEXTS ] = { SAY_SEND,   SAY_STOP, SAY_MORE, SAY_RENAME,
                                                SAY_DELETE, SAY_SURE, SAY_CLOSE };
   const char         *sectionNames[ SECTIONS ] = { say( SAY_GENERAL ), say( SAY_PROFILE ), say( SAY_MEMORY ),
                                                    say( SAY_DATA ), say( SAY_ABOUT ) };
   const char         *themes[] = { say( SAY_LIGHT ), say( SAY_DARK ), say( SAY_SYSTEM ) };
   Text                text     = { NULL, 0, 0 };

   for( int i = 0; i < WEB_TEXTS; ++i )
      WebWindowSetText( window, ( WebText )i, say( library[ i ] ) );

   WebControlSetText( newButton, say( SAY_NEW_CHAT ) );
   WebMenuSetText( account, 1, say( SAY_PROFILE ) );
   WebMenuSetText( account, 2, say( SAY_MEMORY ) );
   WebMenuSetText( account, 3, say( SAY_SETTINGS ) );
   WebMenuSetText( account, 4, say( SAY_ABOUT ) );
   WebMenuSetText( account, 6, say( SAY_QUIT ) );
   showName();

   WebControlSetText( settings, say( SAY_SETTINGS ) );
   WebListSet( sections, sectionIds, sectionNames, SECTIONS );
   WebControlSetText( themeChoice, say( SAY_THEME ) );
   WebControlSetItems( themeChoice, themes, 3 );
   WebControlSetText( languageCombo, say( SAY_LANGUAGE ) );
   WebControlSetText( nameEdit, say( SAY_NAME ) );
   WebControlSetText( profileCombo, say( SAY_PROFILE_SHOW ) );

   putText( &text, say( SAY_FOLDER ) );
   putText( &text, "\n" );
   putText( &text, ownFolder );
#if defined( _WIN32 )
   for( char *c = text.data; *c; ++c )
      if( *c == '/' )
         *c = '\\';
#endif
   WebControlSetText( dataLabel, text.data );
   WebControlSetText( copyLabel, say( SAY_COPY ) );
   WebControlSetText( copyButton, say( SAY_COPY_DELETE ) );
   showCopy();

   text.length = 0;
   putText( &text, "Adagio, " );
   putText( &text, say( SAY_BUILT ) );
   putText( &text, " " __DATE__ "\n" );
   putText( &text, say( SAY_FROM_MEMORY ) );
   WebControlSetText( aboutLabel, text.data );
   free( text.data );

   showList();
   showMemory( NULL );
}

static void languageChosen( WebControl *control, void *cargo )
{
   int chosen = WebControlGetNumber( control ) - 1;

   UNUSED( cargo );
   if( chosen < 0 || chosen >= LANGUAGES )
      return;

   language = chosen;
   changed  = T;
   showTexts();
}

static void nameWritten( WebControl *control, void *cargo )
{
   const char *name = WebControlGetValue( control );

   UNUSED( cargo );
   cutText( userName, sizeof( userName ), name, strlen( name ) );
   changed = T;
   showName();
}

static void settingsClosed( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   touched = time( NULL );
   if( !saveSettings() )
      showError( say( SAY_SETTINGS_SAVE ) );
}

static void showSection( WebControl *control, void *cargo )
{
   const char *id = WebControlGetValue( control );

   UNUSED( cargo );
   for( int i = 0; i < SECTIONS; ++i )
      WebControlSetVisible( pages[ i ], IIF( strcmp( id, sectionIds[ i ] ) == 0, T, F ) );
   showCopy();
   if( strcmp( id, "profile" ) == 0 )
      showProfile( NULL );
}

/* The section to show is given in cargo. */
static void openSettings( WebControl *control, void *cargo )
{
   UNUSED( control );
   touched = time( NULL );
   WebControlSetValue( sections, ( const char * )cargo );
   showSection( sections, NULL );
   WebControlSetVisible( settings, T );
}

static void quit( WebControl *control, void *cargo )
{
   UNUSED( cargo );
   WebWindowClose( WebControlGetWindow( control ) );
}

/* The controls are made without texts, which are filled in later by showTexts.
 */
static void makeSettings( void )
{
   WebControl *row;

   settings = WebDialogNew( window, "" );
   WebControlSetSize( settings, 860, 560 );
   WebControlOnChange( settings, settingsClosed, NULL );
   row = WebRowNew( settings );
   WebControlSetGrow( row, T );
   sections = WebListNew( row );
   WebControlSetGrow( sections, F );
   WebControlSetSize( sections, 160, NIL );
   WebControlOnChange( sections, showSection, NULL );
   for( int i = 0; i < SECTIONS; ++i )
   {
      pages[ i ] = WebColumnNew( row );
      WebControlSetGrow( pages[ i ], T );
   }

   themeChoice = WebChoiceNew( pages[ 0 ], NULL, 0, "", ( int )theme + 1 );
   WebControlOnChange( themeChoice, themeChosen, NULL );
   languageCombo = WebComboNew( pages[ 0 ], languageNames, LANGUAGES, "", language + 1 );
   WebControlOnChange( languageCombo, languageChosen, NULL );
   nameEdit = WebEditNew( pages[ 1 ], userName, "" );
   WebControlOnChange( nameEdit, nameWritten, NULL );
   profileCombo = WebComboNew( pages[ 1 ], NULL, 0, "", 1 );
   WebControlOnChange( profileCombo, partChosen, NULL );
   profileLabel = WebLabelNew( pages[ 1 ], "" );
   profileList  = WebListNew( pages[ 1 ] );
   WebListOnDelete( profileList, deleteLine, NULL );
   memoryLabel = WebLabelNew( pages[ 2 ], "" );
   memoryList  = WebListNew( pages[ 2 ] );
   WebListOnRename( memoryList, correctRecord, NULL );
   WebListOnDelete( memoryList, deleteRecord, NULL );
   dataLabel  = WebLabelNew( pages[ 3 ], "" );
   copyLabel  = WebLabelNew( pages[ 3 ], "" );
   copyButton = WebButtonNew( pages[ 3 ], "" );
   WebControlOnClick( copyButton, deleteCopy, NULL );
   aboutLabel = WebLabelNew( pages[ 4 ], "" );
}

static void makeWindow( void )
{
   WebControl *split = WebSplitNew( window, 260 );
   WebControl *side  = WebSplitPart( split, 1 );
   WebControl *part  = WebSplitPart( split, 2 );

   newButton = WebButtonNew( side, "" );
   WebControlOnClick( newButton, newChat, NULL );
   list = WebListNew( side );
   WebControlOnChange( list, openChat, NULL );
   WebListOnRename( list, renameChat, NULL );
   WebListOnDelete( list, deleteChat, NULL );

   account = WebAccountNew( side, "" );
   WebMenuAdd( account, "", NULL, openSettings, "profile" );
   WebMenuAdd( account, "", NULL, openSettings, "memory" );
   WebMenuAdd( account, "", "Ctrl+,", openSettings, "general" );
   WebMenuAdd( account, "", NULL, openSettings, "about" );
   WebMenuAddSeparator( account );
   WebMenuAdd( account, "", "Ctrl+Q", quit, NULL );

   chatView = WebChatNew( part, "" );
   WebControlOnEnter( chatView, asked, NULL );
}

int main( void )
{
   Text       error = { NULL, 0, 0 };
   AdgMemory *memory;

   makeFolder();
   loadSettings();

   window = WebWindowNew( "Adagio", 1000, 700 );
   if( window == NULL )
   {
      printf( "WebView2 is missing\n" );
      return 1;
   }

   WebWindowSetTheme( window, theme );
   makeWindow();
   makeSettings();
   showTexts();

   /* There is no console in a program with a window, so a problem with the memory
    * is shown in the chat at once.
    */
   memory = openMemory( &error );
   if( memory == NULL )
      showError( error.data );
   adg_close( memory );
   free( error.data );
   begin( T );

   WebControlFocus( chatView );
   while( WebPoll( LOOK_AROUND ) )
      lookAround();

   saveSettings();
   chatClear( &chat );
   dropPending();

   return 0;
}
