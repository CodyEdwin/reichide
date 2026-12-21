/*
 * reichide/core/formatter_profile.h — Eclipse formatter profile import.
 *
 * Responsibility: convert Eclipse `.epf` / `org.eclipse.jdt.core.prefs`
 * preference text containing `org.eclipse.jdt.core.formatter.*` keys into a
 * JDT formatter profile XML document understood by jdtls
 * (`java.format.settings.url`), and validate/extract profile names from
 * existing Eclipse formatter XML files. Pure C, no GTK.
 */
#ifndef REICHIDE_CORE_FORMATTER_PROFILE_H
#define REICHIDE_CORE_FORMATTER_PROFILE_H

#include <glib.h>

/* Convert EPF/prefs preference @epf_text into a single-profile JDT formatter
 * XML document. @profile_name may be NULL/empty for "ReichIDE Imported".
 * Stores newly allocated XML in *@out_xml and setting count (may be NULL) in
 * *@out_count. Returns FALSE with @error when no formatter settings exist or
 * text is empty. */
gboolean rh_formatter_epf_to_xml(const char *epf_text, const char *profile_name,
                                 char **out_xml, guint *out_count,
                                 GError **error);

/* Validate that @xml_text is an Eclipse formatter profiles XML document with
 * at least one profile containing formatter settings. */
gboolean rh_formatter_xml_valid(const char *xml_text, GError **error);

/* Return the first profile name in @xml_text (newly allocated), or NULL. */
char *rh_formatter_profile_name_from_xml(const char *xml_text);

/* Import @source_path (EPF/prefs or formatter XML) and write a normalized
 * formatter XML document to @target_xml_path atomically. Stores the imported
 * profile name in *@out_profile_name when non-NULL (caller frees). */
gboolean rh_formatter_import_file(const char *source_path,
                                  const char *target_xml_path,
                                  char **out_profile_name, GError **error);

#endif /* REICHIDE_CORE_FORMATTER_PROFILE_H */
