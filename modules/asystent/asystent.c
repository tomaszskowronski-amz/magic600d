/**
 * Asystent PL - sceny jednym kliknieciem, doradca ustawien, skan dokumentow.
 *
 * Wszystko dziala w aparacie. "Doradca" to proste reguly liczone
 * z biezacych ustawien (czas, ISO, przyslona, ogniskowa), nie siec neuronowa.
 *
 * Teksty sa bez polskich znakow: czcionki aparatu maja tylko ASCII.
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <menu.h>
#include <config.h>
#include <lens.h>
#include <shoot.h>
#include <bmp.h>
#include <beep.h>
#include <zebra.h>

/* 600D: matryca APS-C, mnoznik 1.6 (liczony jako 16/10) */
#define KROP_X10 16

#define BEZ_ZMIAN (-1000)

static CONFIG_INT("asystent.scena", scena_wybrana, 0);
static CONFIG_INT("asystent.skan.strony", skan_strony, 10);
static CONFIG_INT("asystent.skan.przerwa", skan_przerwa, 5);
static CONFIG_INT("asystent.skan.af", skan_af, 1);
static CONFIG_INT("asystent.ostrzezenia", ostrzezenia_na_zywo, 0);

static int zadanie_dziala = 0;
static int uwaga_pokazana = 0;

/* ------------------------------------------------------------------ sceny */

struct ml_opcja
{
    const char * zakladka;
    const char * wpis;
    int wartosc;
};

#define MAX_OPCJI 4

struct scena
{
    const char * opis;
    int iso_raw;        /* 0 = bez zmian */
    int przyslona_x10;  /* 0 = bez zmian */
    int czas_ms;        /* 0 = bez zmian, -1 = z reguly 500 */
    int korekta_ev8;    /* w 1/8 EV; BEZ_ZMIAN = nie ruszaj */
    struct ml_opcja ml[MAX_OPCJI];
};

/* kolejnosc jak w CHOICES() w menu ponizej */
static const struct scena sceny[] =
{
    {   /* Portret */
        .opis = "ISO 200, f/2.8. Ostrosc na oko.",
        .iso_raw = ISO_200, .przyslona_x10 = 28, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Intervalometer", 0}, {"Shoot", "Motion Detect", 0} },
    },
    {   /* Sport */
        .opis = "1/1000 s, ISO 800. Wlacz serie zdjec.",
        .iso_raw = ISO_800, .czas_ms = 1, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Intervalometer", 0} },
    },
    {   /* Krajobraz */
        .opis = "ISO 100, f/8, zebry i histogram.",
        .iso_raw = ISO_100, .przyslona_x10 = 80, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Overlay", "Zebras", 1}, {"Overlay", "Histogram", 1} },
    },
    {   /* HDR */
        .opis = "Bracketing wlaczony. Nacisnij spust raz.",
        .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Advanced Bracket", 1} },
    },
    {   /* Timelapse */
        .opis = "Interwalometr i Auto ETTR wlaczone.",
        .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Intervalometer", 1}, {"Expo", "Auto ETTR", 1} },
    },
    {   /* Astro */
        .opis = "ISO 1600, czas z reguly 500.",
        .iso_raw = ISO_1600, .czas_ms = -1, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Overlay", "Zebras", 0}, {"Shoot", "Motion Detect", 0} },
    },
    {   /* Makro */
        .opis = "ISO 100, f/8, blokada lustra.",
        .iso_raw = ISO_100, .przyslona_x10 = 80, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Mirror Lockup", 1} },
    },
    {   /* Skan dok. */
        .opis = "ISO 100, f/8, +1 EV. Tryb Av, aparat nad kartka.",
        .iso_raw = ISO_100, .przyslona_x10 = 80, .korekta_ev8 = 8,
        .ml = { {"Shoot", "Intervalometer", 0}, {"Shoot", "Motion Detect", 0},
                {"Overlay", "Zebras", 0} },
    },
    {   /* Ruch */
        .opis = "Zdjecie, gdy cos sie ruszy w kadrze.",
        .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Shoot", "Motion Detect", 1} },
    },
    {   /* Zwierzeta */
        .opis = "ISO 800, zdjecie gdy obiekt wejdzie w ostrosc (MF).",
        .iso_raw = ISO_800, .korekta_ev8 = BEZ_ZMIAN,
        .ml = { {"Focus", "Trap Focus", 1} },
    },
};

#define ILE_SCEN ((int) COUNT(sceny))
#define SCENA_SKAN 7

static int ogniskowa(void)
{
    return lens_info.focal_len ? (int) lens_info.focal_len : 50;
}

/* najdluzszy czas bez smug gwiazd, w ms (regula 500 z mnoznikiem matrycy) */
static int astro_max_ms(void)
{
    int ms = 500 * 1000 * 10 / (ogniskowa() * KROP_X10);
    return MIN(ms, 30000);
}

static int przyslona_raw(int x10)
{
    int najlepszy = 0;
    int roznica = 100000;
    for (int i = 0; i < APERTURE_ARRAY_LEN; i++)
    {
        int d = ABS((int) values_aperture[i] - x10);
        if (codes_aperture[i] && d < roznica)
        {
            roznica = d;
            najlepszy = codes_aperture[i];
        }
    }
    /* obiektyw moze nie miec tak jasnej lub tak ciemnej przyslony */
    if (lens_info.raw_aperture_min && najlepszy < lens_info.raw_aperture_min)
        najlepszy = lens_info.raw_aperture_min;
    if (lens_info.raw_aperture_max && najlepszy > lens_info.raw_aperture_max)
        najlepszy = lens_info.raw_aperture_max;
    return najlepszy;
}

/* zwraca liczbe ustawien, ktorych nie udalo sie zmienic */
static int zastosuj_scene(const struct scena * s)
{
    int bledy = 0;

    if (s->iso_raw && !lens_set_rawiso(s->iso_raw)) bledy++;

    if (s->przyslona_x10)
    {
        int raw = przyslona_raw(s->przyslona_x10);
        if (!raw || !lens_set_rawaperture(raw)) bledy++;
    }

    if (s->czas_ms)
    {
        int ms = s->czas_ms < 0 ? astro_max_ms() : s->czas_ms;
        if (!lens_set_rawshutter(shutter_ms_to_raw(ms))) bledy++;
    }

    /* w trybie M aparat nie ma korekty ekspozycji, wiec to nie jest blad */
    if (s->korekta_ev8 != BEZ_ZMIAN && shooting_mode != SHOOTMODE_M
        && !lens_set_ae(s->korekta_ev8)) bledy++;

    for (int i = 0; i < MAX_OPCJI; i++)
    {
        const struct ml_opcja * o = &s->ml[i];
        if (!o->wpis) break;
        if (menu_set_value_from_script(o->zakladka, o->wpis, o->wartosc) != 1) bledy++;
    }

    return bledy;
}

static void scena_task(int nr)
{
    if (nr < 0 || nr >= ILE_SCEN) return;

    int bledy = zastosuj_scene(&sceny[nr]);
    if (bledy)
    {
        NotifyBox(5000, "%s\nNie ustawiono: %d (zalezy od trybu M/Av/Tv).", sceny[nr].opis, bledy);
    }
    else
    {
        NotifyBox(4000, "%s", sceny[nr].opis);
    }
    zadanie_dziala = 0;
}

static MENU_SELECT_FUNC(scena_zastosuj)
{
    if (zadanie_dziala) return;
    zadanie_dziala = 1;
    run_in_separate_task(scena_task, scena_wybrana);
}

static void wylacz_task(int unused)
{
    static const struct ml_opcja automaty[] =
    {
        {"Shoot", "Intervalometer", 0},
        {"Shoot", "Motion Detect", 0},
        {"Shoot", "Advanced Bracket", 0},
        {"Shoot", "Mirror Lockup", 0},
        {"Focus", "Trap Focus", 0},
        {"Expo", "Auto ETTR", 0},
    };

    for (int i = 0; i < (int) COUNT(automaty); i++)
    {
        menu_set_value_from_script(automaty[i].zakladka, automaty[i].wpis, 0);
    }
    lens_set_ae(0);
    NotifyBox(3000, "Automaty wylaczone, korekta 0 EV.");
    zadanie_dziala = 0;
}

static MENU_SELECT_FUNC(automaty_wylacz)
{
    if (zadanie_dziala) return;
    zadanie_dziala = 1;
    run_in_separate_task(wylacz_task, 0);
}

/* ---------------------------------------------------------------- doradca */

/* mianownik najdluzszego bezpiecznego czasu z reki: 1/(ogniskowa * 1.6) */
static int bezpieczny_mianownik(void)
{
    return ogniskowa() * KROP_X10 / 10;
}

static int grozi_poruszenie(void)
{
    if (!lens_info.raw_shutter) return 0;       /* czas nieznany (np. tryb auto) */
    int ms = raw2shutter_ms(lens_info.raw_shutter);
    return ms * bezpieczny_mianownik() > 1000;
}

#define MAX_UWAG 4
#define DLUGOSC_UWAGI 70

static int zbierz_uwagi(char uwagi[MAX_UWAG][DLUGOSC_UWAGI])
{
    int n = 0;

    if (grozi_poruszenie())
    {
        snprintf(uwagi[n++], DLUGOSC_UWAGI, "Ryzyko poruszenia: 1/%d s lub krocej, albo statyw.",
                 bezpieczny_mianownik());
    }
    if (lens_info.iso > 1600)
    {
        snprintf(uwagi[n++], DLUGOSC_UWAGI, "ISO %d: duzy szum. Sprobuj 1600 lub mniej.",
                 lens_info.iso);
    }
    if (lens_info.aperture > 110)
    {
        snprintf(uwagi[n++], DLUGOSC_UWAGI, "Przyslona ponad f/11 zmniejsza ostrosc.");
    }
    if (lens_info.ae >= 16 || lens_info.ae <= -16)
    {
        snprintf(uwagi[n++], DLUGOSC_UWAGI, "Korekta ekspozycji %d EV. Czy to celowo?",
                 lens_info.ae / 8);
    }
    return n;
}

static MENU_UPDATE_FUNC(doradca_update)
{
    char uwagi[MAX_UWAG][DLUGOSC_UWAGI];
    int n = zbierz_uwagi(uwagi);

    if (n == 0)
    {
        MENU_SET_VALUE("OK");
        MENU_SET_WARNING(MENU_WARN_INFO, "Ustawienia wygladaja dobrze.");
        return;
    }

    if (uwaga_pokazana >= n) uwaga_pokazana = 0;
    MENU_SET_VALUE("uwagi: %d", n);
    MENU_SET_WARNING(MENU_WARN_ADVICE, "%d/%d: %s", uwaga_pokazana + 1, n, uwagi[uwaga_pokazana]);
}

static MENU_SELECT_FUNC(doradca_nastepna)
{
    uwaga_pokazana++;
}

static MENU_UPDATE_FUNC(astro_update)
{
    MENU_SET_VALUE("%d s", astro_max_ms() / 1000);
    if (!lens_info.focal_len)
    {
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Obiektyw nie podaje ogniskowej. Licze dla 50 mm.");
    }
}

static MENU_UPDATE_FUNC(hiperfokalna_update)
{
    if (!lens_info.hyperfocal)
    {
        MENU_SET_VALUE("brak danych");
        return;
    }
    int cm = lens_info.hyperfocal / 10;
    MENU_SET_VALUE("%d.%d m", cm / 100, (cm % 100) / 10);
}

/* ostrzezenie na ekranie, gdy czas robi sie za dlugi do zdjec z reki */
static unsigned int asystent_shoot_cbr()
{
    static int ostatnio = 0;
    static int bylo_zle = 0;

    if (!ostrzezenia_na_zywo) return 0;
    if (!should_run_polling_action(2000, &ostatnio)) return 0;
    if (zadanie_dziala || gui_menu_shown() || is_movie_mode() || !display_idle()) return 0;

    int zle = grozi_poruszenie();
    if (zle && !bylo_zle)
    {
        NotifyBox(3000, "Ryzyko poruszenia: 1/%d s lub krocej", bezpieczny_mianownik());
    }
    bylo_zle = zle;
    return 0;
}

/* ------------------------------------------------------------------- skan */

static int skan_przerwany(void)
{
    return get_halfshutter_pressed() || gui_menu_shown();
}

static void skan_task(int unused)
{
    gui_stop_menu();
    msleep(1000);

    zastosuj_scene(&sceny[SCENA_SKAN]);

    int zrobione = 0;
    int przerwano = 0;

    for (int strona = 1; strona <= skan_strony && !przerwano; strona++)
    {
        for (int s = skan_przerwa; s > 0; s--)
        {
            NotifyBox(1200, "Strona %d/%d: zdjecie za %d s\nPol-wcisniecie spustu = stop",
                      strona, skan_strony, s);
            msleep(1000);
            if (skan_przerwany())
            {
                przerwano = 1;
                break;
            }
        }
        if (przerwano) break;

        NotifyBoxHide();
        msleep(300);
        lens_take_picture(64, skan_af);
        zrobione++;
    }

    beep();
    NotifyBox(5000, "Skan: %d stron%s", zrobione, przerwano ? " (przerwano)" : "");
    zadanie_dziala = 0;
}

static MENU_SELECT_FUNC(skan_start)
{
    if (zadanie_dziala) return;
    zadanie_dziala = 1;
    run_in_separate_task(skan_task, 0);
}

/* ------------------------------------------------------------------- menu */

static struct menu_entry asystent_menu[] =
{
    {
        .name = "Asystent PL",
        .select = menu_open_submenu,
        .help = "Sceny, doradca ustawien, skan dokumentow.",
        .submenu_width = 710,
        .children = (struct menu_entry[])
        {
            {
                .name = "Scena",
                .priv = &scena_wybrana,
                .max = ILE_SCEN - 1,
                .choices = CHOICES("Portret", "Sport", "Krajobraz", "HDR", "Timelapse",
                                   "Astro", "Makro", "Skan dok.", "Ruch", "Zwierzeta"),
                .help = "Wybierz scene, potem uzyj: Zastosuj scene.",
            },
            {
                .name = "Zastosuj scene",
                .select = scena_zastosuj,
                .help = "Ustawia ISO, przyslone, czas i funkcje ML dla sceny.",
                .help2 = "Najlepiej w trybie M. Cofniecie: Wylacz automaty.",
            },
            {
                .name = "Wylacz automaty",
                .select = automaty_wylacz,
                .help = "Wylacza interwalometr, bracketing, wykrywanie ruchu,",
                .help2 = "trap focus, blokade lustra, Auto ETTR. Korekta na 0 EV.",
            },
            {
                .name = "Doradca",
                .select = doradca_nastepna,
                .update = doradca_update,
                .help = "Sprawdza czas, ISO, przyslone i korekte.",
                .help2 = "SET pokazuje nastepna uwage.",
            },
            {
                .name = "Ostrzezenia na zywo",
                .priv = &ostrzezenia_na_zywo,
                .max = 1,
                .help = "Komunikat na ekranie, gdy czas jest za dlugi z reki.",
            },
            {
                .name = "Astro: max czas",
                .update = astro_update,
                .help = "Najdluzszy czas bez smug gwiazd (regula 500).",
            },
            {
                .name = "Hiperfokalna",
                .update = hiperfokalna_update,
                .help = "Ustaw ostrosc na te odleglosc: ostro do nieskonczonosci.",
            },
            {
                .name = "Skan: start",
                .select = skan_start,
                .help = "Ustawia scene Skan, odlicza i robi zdjecie co kartke.",
                .help2 = "Pol-wcisniecie spustu przerywa.",
            },
            {
                .name = "Skan: stron",
                .priv = &skan_strony,
                .min = 1,
                .max = 200,
                .help = "Ile stron w serii.",
            },
            {
                .name = "Skan: przerwa",
                .priv = &skan_przerwa,
                .min = 2,
                .max = 30,
                .unit = UNIT_TIME,
                .help = "Czas na zmiane kartki.",
            },
            {
                .name = "Skan: autofokus",
                .priv = &skan_af,
                .max = 1,
                .help = "Ostrzy przed kazda strona. Wylacz przy recznej ostrosci.",
            },
            MENU_EOL
        },
    },
};

static unsigned int asystent_init()
{
    menu_add("Shoot", asystent_menu, COUNT(asystent_menu));
    return 0;
}

static unsigned int asystent_deinit()
{
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(asystent_init)
    MODULE_DEINIT(asystent_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, asystent_shoot_cbr, 0)
MODULE_CBRS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(scena_wybrana)
    MODULE_CONFIG(skan_strony)
    MODULE_CONFIG(skan_przerwa)
    MODULE_CONFIG(skan_af)
    MODULE_CONFIG(ostrzezenia_na_zywo)
MODULE_CONFIGS_END()
