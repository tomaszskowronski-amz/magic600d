#ifndef _lang_h_
#define _lang_h_

/* Menu translation (Polish).
 *
 * Returns the translated text, or the same pointer when there is
 * no translation (file missing, language set to English, unknown text).
 *
 * Only call this from drawing code: menu look-ups by name must keep
 * using the original English strings.
 */
const char * lang_tr(const char * text);

#endif
