/* Menu translation (Polish) for Magic Lantern.
 *
 * The dictionary is a text file on the card: ML/LANG/PL.LNG
 * One entry per line:  English text <TAB> Polish text
 * It is read once, the first time the menu is drawn.
 * Without the file the menus stay in English.
 *
 * The camera fonts only have ASCII glyphs, so the Polish text
 * is written without diacritics.
 */

#include "dryos.h"
#include "config.h"
#include "menu.h"
#include "fio-ml.h"
#include "lang.h"

#define LANG_FILE "ML/LANG/PL.LNG"

static CONFIG_INT("menu.lang.pl", lang_polish, 1);

struct lang_pair
{
    const char * en;
    const char * pl;
};

enum { LANG_NOT_TRIED, LANG_LOADING, LANG_READY, LANG_FAILED };

static struct lang_pair * lang_table = 0;
static int lang_count = 0;
static int lang_state = LANG_NOT_TRIED;

/* the file may be edited by hand, so do not trust its order */
static void lang_sort(struct lang_pair * t, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2)
    {
        for (int i = gap; i < n; i++)
        {
            struct lang_pair tmp = t[i];
            int j = i;
            while (j >= gap && strcmp(t[j - gap].en, tmp.en) > 0)
            {
                t[j] = t[j - gap];
                j -= gap;
            }
            t[j] = tmp;
        }
    }
}

static void lang_load(void)
{
    int size = 0;
    char * tmp = (char *) read_entire_file(LANG_FILE, &size);
    if (!tmp)
    {
        lang_state = LANG_FAILED;
        return;
    }

    /* read_entire_file allocates temporary memory, which may come from the
     * shoot_malloc pool. Canon needs that pool empty for some operations
     * (see mem.c), so it must not be held. Keep a copy in regular memory. */
    char * buf = malloc(size + 1);
    if (buf) memcpy(buf, tmp, size + 1);
    fio_free(tmp);
    if (!buf)
    {
        lang_state = LANG_FAILED;
        return;
    }

    /* upper bound for the number of entries */
    int lines = 1;
    for (int i = 0; i < size; i++)
    {
        if (buf[i] == '\n') lines++;
    }

    struct lang_pair * table = malloc(lines * sizeof(struct lang_pair));
    if (!table)
    {
        free(buf);
        lang_state = LANG_FAILED;
        return;
    }

    /* split the buffer in place; read_entire_file leaves room for the last terminator */
    int n = 0;
    char * p = buf;
    char * end = buf + size;
    while (p < end && n < lines)
    {
        char * line = p;
        char * tab = 0;
        while (p < end && *p != '\n')
        {
            if (*p == '\t' && !tab) tab = p;
            p++;
        }
        char * eol = p;
        if (p < end) p++;
        if (eol > line && eol[-1] == '\r') eol--;
        *eol = 0;

        if (!tab || tab == line || tab + 1 >= eol) continue;
        *tab = 0;
        table[n].en = line;
        table[n].pl = tab + 1;
        n++;
    }

    if (n == 0)
    {
        free(table);
        free(buf);
        lang_state = LANG_FAILED;
        return;
    }

    lang_sort(table, n);
    lang_table = table;
    lang_count = n;
    lang_state = LANG_READY;    /* buf stays allocated: the table points into it */
}

const char * lang_tr(const char * text)
{
    if (!lang_polish || !text || !text[0]) return text;

    if (lang_state == LANG_NOT_TRIED)
    {
        lang_state = LANG_LOADING;
        lang_load();
    }
    if (lang_state != LANG_READY || !lang_table) return text;

    int lo = 0;
    int hi = lang_count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        int c = strcmp(text, lang_table[mid].en);
        if (c == 0) return lang_table[mid].pl;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return text;
}

static MENU_UPDATE_FUNC(lang_update)
{
    if (lang_polish && lang_state == LANG_FAILED)
    {
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Brak pliku " LANG_FILE " na karcie.");
    }
}

static struct menu_entry lang_menu[] =
{
    {
        .name    = "Menu language",
        .priv    = &lang_polish,
        .max     = 1,
        .update  = lang_update,
        .choices = CHOICES("English", "Polski"),
        .help    = "Language of the ML menus. Polish needs " LANG_FILE ".",
    },
};

static void lang_init()
{
    menu_add("Prefs", lang_menu, COUNT(lang_menu));
}

INIT_FUNC("lang.init", lang_init);
