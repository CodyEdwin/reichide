/*
 * reichide/core/project.c — Java project scaffolding and validation.
 */
#include "reichide/core/project.h"

#include "reichide/core/fileops.h"
#include "reichide/core/util.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const KIND_LABELS[] = {
    "Gradle Java Application",
    "Gradle Java Library",
    "Plain Java Project",
};

const char *rh_project_kind_label(RhProjectKind kind) {
    if ((guint)kind >= G_N_ELEMENTS(KIND_LABELS)) {
        return KIND_LABELS[0];
    }
    return KIND_LABELS[kind];
}

const char *const *rh_project_kind_labels(guint *out_count) {
    if (out_count != NULL) {
        *out_count = G_N_ELEMENTS(KIND_LABELS);
    }
    return KIND_LABELS;
}

gboolean rh_project_is_gradle(const char *folder) {
    if (folder == NULL || folder[0] == '\0') {
        return FALSE;
    }
    static const char *const markers[] = {
        "settings.gradle", "settings.gradle.kts",
        "build.gradle", "build.gradle.kts",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(markers); i++) {
        char *path = g_build_filename(folder, markers[i], NULL);
        gboolean found = g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_free(path);
        if (found) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean is_java_keyword(const char *word) {
    static const char *const keywords[] = {
        "abstract", "assert", "boolean", "break", "byte", "case", "catch",
        "char", "class", "const", "continue", "default", "do", "double",
        "else", "enum", "extends", "final", "finally", "float", "for",
        "goto", "if", "implements", "import", "instanceof", "int",
        "interface", "long", "native", "new", "package", "private",
        "protected", "public", "return", "short", "static", "strictfp",
        "super", "switch", "synchronized", "this", "throw", "throws",
        "transient", "try", "void", "volatile", "while", "true", "false",
        "null", "_",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(keywords); i++) {
        if (g_strcmp0(word, keywords[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean valid_identifier(const char *word, const char *what,
                                 GError **error) {
    if (word == NULL || word[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "%s is required", what);
        return FALSE;
    }
    if (!g_utf8_validate(word, -1, NULL)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "%s must be valid UTF-8", what);
        return FALSE;
    }
    const char *p = word;
    gunichar first = g_utf8_get_char(p);
    if (!(g_unichar_isalpha(first) || first == '_' || first == '$')) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "%s must start with a letter, '_' or '$'", what);
        return FALSE;
    }
    for (p = g_utf8_next_char(p); *p != '\0'; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (!(g_unichar_isalnum(ch) || ch == '_' || ch == '$')) {
            char encoded[8];
            int len = g_unichar_to_utf8(ch, encoded);
            encoded[len] = '\0';
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "%s contains invalid character '%s'", what,
                        encoded);
            return FALSE;
        }
    }
    if (is_java_keyword(word)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "%s cannot be a Java keyword: %s", what, word);
        return FALSE;
    }
    return TRUE;
}

gboolean rh_project_validate_package(const char *package_name,
                                     gboolean allow_empty, GError **error) {
    const char *pkg = package_name != NULL ? package_name : "";
    if (pkg[0] == '\0') {
        if (allow_empty) {
            return TRUE;
        }
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Package name is required");
        return FALSE;
    }
    if (!g_utf8_validate(pkg, -1, NULL)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Package name must be valid UTF-8");
        return FALSE;
    }
    char **parts = g_strsplit(pkg, ".", -1);
    gboolean ok = TRUE;
    for (int i = 0; parts[i] != NULL; i++) {
        GError *local = NULL;
        if (parts[i][0] == '\0' ||
            !valid_identifier(parts[i], "Package segment", &local)) {
            if (local != NULL) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Invalid package '%s': %s", pkg, local->message);
                g_clear_error(&local);
            } else {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Invalid package '%s': empty segment", pkg);
            }
            ok = FALSE;
            break;
        }
    }
    g_strfreev(parts);
    return ok;
}

gboolean rh_project_validate_class_name(const char *class_name,
                                        GError **error) {
    return valid_identifier(class_name, "Class name", error);
}

static char *escape_gradle(const char *text) {
    GString *out = g_string_new(NULL);
    for (const char *p = text != NULL ? text : ""; *p != '\0'; p++) {
        if (*p == '\\' || *p == '\'') {
            g_string_append_c(out, '\\');
        }
        g_string_append_c(out, *p);
    }
    return g_string_free(out, FALSE);
}

static char *escape_java_string(const char *text) {
    GString *out = g_string_new(NULL);
    for (const char *p = text != NULL ? text : ""; *p != '\0'; p++) {
        if (*p == '\\' || *p == '"') {
            g_string_append_c(out, '\\');
        }
        g_string_append_c(out, *p);
    }
    return g_string_free(out, FALSE);
}

static char *escape_xml(const char *text) {
    GString *out = g_string_new(NULL);
    for (const char *p = text != NULL ? text : ""; *p != '\0'; p++) {
        switch (*p) {
        case '&': g_string_append(out, "&amp;"); break;
        case '<': g_string_append(out, "&lt;"); break;
        case '>': g_string_append(out, "&gt;"); break;
        case '"': g_string_append(out, "&quot;"); break;
        case '\'': g_string_append(out, "&apos;"); break;
        default: g_string_append_c(out, *p); break;
        }
    }
    return g_string_free(out, FALSE);
}

static char *package_path(const char *package_name) {
    if (package_name == NULL || package_name[0] == '\0') {
        return g_strdup("");
    }
    char **parts = g_strsplit(package_name, ".", -1);
    char *joined = g_strjoinv(G_DIR_SEPARATOR_S, parts);
    g_strfreev(parts);
    return joined;
}

static gboolean ensure_dir(const char *path, GError **error) {
    if (g_mkdir_with_parents(path, 0755) != 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create folder %s: %s", path, g_strerror(saved));
        return FALSE;
    }
    return TRUE;
}

static gboolean write_text(const char *path, const char *text,
                           GError **error) {
    return rh_write_file_atomic(path, text, strlen(text), error);
}

static gboolean create_dirs_and_files(const char *target, const char *name,
                                      RhProjectKind kind,
                                      const char *package_name,
                                      const char *main_class,
                                      gboolean create_sample,
                                      GError **error) {
    char *pkg_path = package_path(package_name);
    gboolean gradle = kind != RH_PROJECT_PLAIN_JAVA;
    char *java_root = gradle
        ? g_build_filename(target, "src", "main", "java", NULL)
        : g_build_filename(target, "src", NULL);
    gboolean ok = ensure_dir(java_root, error);
    if (ok && create_sample && pkg_path[0] != '\0') {
        char *pkg_dir = g_build_filename(java_root, pkg_path, NULL);
        ok = ensure_dir(pkg_dir, error);
        g_free(pkg_dir);
    }
    if (!ok) {
        g_free(java_root);
        g_free(pkg_path);
        return FALSE;
    }

    if (gradle) {
        char *settings_path = g_build_filename(target, "settings.gradle", NULL);
        char *escaped_name = escape_gradle(name);
        char *settings = g_strdup_printf("rootProject.name = '%s'\n",
                                         escaped_name);
        ok = write_text(settings_path, settings, error);
        g_free(settings);
        g_free(escaped_name);
        g_free(settings_path);
        if (ok) {
            const char *group = package_name != NULL && package_name[0] != '\0'
                                    ? package_name : "org.example";
            char *escaped_group = escape_gradle(group);
            char *main_class_full = package_name != NULL &&
                                            package_name[0] != '\0'
                                        ? g_strdup_printf("%s.%s", package_name,
                                                          main_class)
                                        : g_strdup(main_class);
            char *escaped_main = escape_gradle(main_class_full);
            char *build = kind == RH_PROJECT_GRADLE_APP
                ? g_strdup_printf(
                      "plugins {\n"
                      "    id 'application'\n"
                      "}\n\n"
                      "group = '%s'\n"
                      "version = '0.1.0'\n\n"
                      "repositories {\n"
                      "    mavenCentral()\n"
                      "}\n\n"
                      "application {\n"
                      "    mainClass = '%s'\n"
                      "}\n",
                      escaped_group, escaped_main)
                : g_strdup_printf(
                      "plugins {\n"
                      "    id 'java-library'\n"
                      "}\n\n"
                      "group = '%s'\n"
                      "version = '0.1.0'\n\n"
                      "repositories {\n"
                      "    mavenCentral()\n"
                      "}\n",
                      escaped_group);
            char *build_path = g_build_filename(target, "build.gradle", NULL);
            ok = write_text(build_path, build, error);
            g_free(build_path);
            g_free(build);
            g_free(escaped_main);
            g_free(main_class_full);
            g_free(escaped_group);
        }
    } else {
        char *escaped = escape_xml(name);
        char *project_xml = g_strdup_printf(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<projectDescription>\n"
            "\t<name>%s</name>\n"
            "\t<comment></comment>\n"
            "\t<projects></projects>\n"
            "\t<buildSpec>\n"
            "\t\t<buildCommand>\n"
            "\t\t\t<name>org.eclipse.jdt.core.javabuilder</name>\n"
            "\t\t\t<arguments></arguments>\n"
            "\t\t</buildCommand>\n"
            "\t</buildSpec>\n"
            "\t<natures>\n"
            "\t\t<nature>org.eclipse.jdt.core.javanature</nature>\n"
            "\t</natures>\n"
            "</projectDescription>\n",
            escaped);
        char *classpath_xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<classpath>\n"
            "\t<classpathentry kind=\"src\" path=\"src\"/>\n"
            "\t<classpathentry kind=\"con\" path=\"org.eclipse.jdt.launching.JRE_CONTAINER\"/>\n"
            "\t<classpathentry kind=\"output\" path=\"bin\"/>\n"
            "</classpath>\n";
        if (ok) {
            char *path = g_build_filename(target, ".project", NULL);
            ok = write_text(path, project_xml, error);
            g_free(path);
        }
        if (ok) {
            char *path = g_build_filename(target, ".classpath", NULL);
            ok = write_text(path, classpath_xml, error);
            g_free(path);
        }
        if (ok) {
            char *settings_dir = g_build_filename(target, ".settings", NULL);
            ok = ensure_dir(settings_dir, error);
            if (ok) {
                char *prefs_path = g_build_filename(
                    settings_dir, "org.eclipse.jdt.core.prefs", NULL);
                const char *prefs =
                    "eclipse.preferences.version=1\n"
                    "org.eclipse.jdt.core.compiler.codegen.targetPlatform=17\n"
                    "org.eclipse.jdt.core.compiler.compliance=17\n"
                    "org.eclipse.jdt.core.compiler.source=17\n"
                    "org.eclipse.core.resources.encoding=UTF-8\n";
                ok = write_text(prefs_path, prefs, error);
                g_free(prefs_path);
            }
            g_free(settings_dir);
        }
        g_free(project_xml);
        g_free(escaped);
    }

    if (ok && create_sample) {
        char *class_file = g_strdup_printf("%s.java", main_class);
        char *pkg_dir = pkg_path[0] != '\0'
                            ? g_build_filename(java_root, pkg_path, NULL)
                            : g_strdup(java_root);
        char *source_path = g_build_filename(pkg_dir, class_file, NULL);
        char *escaped_name = escape_java_string(name);
        char *package_line = package_name != NULL && package_name[0] != '\0'
            ? g_strdup_printf("package %s;\n\n", package_name)
            : g_strdup("");
        char *source = kind == RH_PROJECT_GRADLE_LIBRARY
            ? g_strdup_printf(
                  "%s/** Sample library class generated by ReichIDE. */\n"
                  "public final class %s {\n\n"
                  "    public String greet() {\n"
                  "        return \"Hello from %s!\";\n"
                  "    }\n"
                  "}\n",
                  package_line, main_class, escaped_name)
            : g_strdup_printf(
                  "%s/** Sample application generated by ReichIDE. */\n"
                  "public class %s {\n\n"
                  "    public static void main(String[] args) {\n"
                  "        System.out.println(\"Hello from %s!\");\n"
                  "    }\n"
                  "}\n",
                  package_line, main_class, escaped_name);
        ok = write_text(source_path, source, error);
        g_free(source);
        g_free(package_line);
        g_free(escaped_name);
        g_free(source_path);
        g_free(pkg_dir);
        g_free(class_file);
    }
    if (gradle) {
        /* Default source layout also has test roots in Gradle projects. */
        if (ok) {
            char *test_java = g_build_filename(target, "src", "test", "java",
                                               NULL);
            ok = ensure_dir(test_java, error);
            g_free(test_java);
        }
    }
    g_free(java_root);
    g_free(pkg_path);
    return ok;
}

gboolean rh_project_create(const char *location, const char *name,
                           RhProjectKind kind, const char *package_name,
                           const char *main_class, gboolean create_sample,
                           char **out_project_dir, GError **error) {
    if (out_project_dir != NULL) {
        *out_project_dir = NULL;
    }
    if (location == NULL || location[0] == '\0' ||
        !g_file_test(location, G_FILE_TEST_IS_DIR)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "Project location is not an existing folder");
        return FALSE;
    }
    GError *local = NULL;
    if (name == NULL || !rh_fileops_validate_name(name, &local)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Invalid project name: %s",
                    local != NULL ? local->message : "name is required");
        g_clear_error(&local);
        return FALSE;
    }
    if ((guint)kind >= G_N_ELEMENTS(KIND_LABELS)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Unknown project type");
        return FALSE;
    }
    if (!rh_project_validate_package(package_name, TRUE, error)) {
        return FALSE;
    }
    if (!rh_project_validate_class_name(main_class, error)) {
        return FALSE;
    }
    char *target = g_build_filename(location, name, NULL);
    GStatBuf st;
    if (g_lstat(target, &st) == 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                    "A file or folder named '%s' already exists in %s",
                    name, location);
        g_free(target);
        return FALSE;
    }
    if (!rh_fileops_create_dir(target, error)) {
        g_free(target);
        return FALSE;
    }
    if (!create_dirs_and_files(target, name, kind, package_name, main_class,
                               create_sample, error)) {
        GError *ignored = NULL;
        rh_fileops_delete(target, &ignored);
        g_clear_error(&ignored);
        g_free(target);
        return FALSE;
    }
    if (out_project_dir != NULL) {
        *out_project_dir = g_canonicalize_filename(target, NULL);
    }
    g_free(target);
    return TRUE;
}

/* ---- import existing project ----------------------------------------- */

/* Copy all bytes from @src to a new file @dst; @mode supplies permission
 * bits. Handles short writes/reads and EINTR, and removes a partial file on
 * failure so the caller's cleanup never leaves debris. */
static gboolean copy_regular_file(const char *src, const char *dst,
                                  mode_t mode, GError **error) {
    int in_fd = g_open(src, O_RDONLY, 0);
    if (in_fd < 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot read %s: %s", src, g_strerror(saved));
        return FALSE;
    }
    int out_fd = g_open(dst, O_WRONLY | O_CREAT | O_EXCL,
                        mode & 0777, 0);
    if (out_fd < 0) {
        int saved = errno;
        close(in_fd);
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create %s: %s", dst, g_strerror(saved));
        return FALSE;
    }
    char buffer[65536];
    gboolean ok = TRUE;
    for (;;) {
        ssize_t got = read(in_fd, buffer, sizeof(buffer));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            int saved = errno;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                        "Cannot read %s: %s", src, g_strerror(saved));
            ok = FALSE;
            break;
        }
        if (got == 0) {
            break;
        }
        gsize offset = 0;
        while (offset < (gsize)got) {
            ssize_t wrote = write(out_fd, buffer + offset,
                                  (gsize)got - offset);
            if (wrote < 0) {
                if (errno == EINTR) {
                    continue;
                }
                int saved = errno;
                g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                            "Cannot write %s: %s", dst, g_strerror(saved));
                ok = FALSE;
                break;
            }
            offset += (gsize)wrote;
        }
        if (!ok) {
            break;
        }
    }
    if (ok && fchmod(out_fd, mode & 0777) != 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot set permissions on %s: %s", dst,
                    g_strerror(saved));
        ok = FALSE;
    }
    if (close(out_fd) != 0 && ok) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot close %s: %s", dst, g_strerror(saved));
        ok = FALSE;
    }
    if (close(in_fd) != 0 && ok) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot close %s: %s", src, g_strerror(saved));
        ok = FALSE;
    }
    if (!ok) {
        g_unlink(dst);
    }
    return ok;
}

/* Recreate @src symlink as a symlink at @dst without dereferencing it. */
static gboolean copy_symlink_file(const char *src, const char *dst,
                                  GStatBuf st, GError **error) {
    gsize cap = st.st_size > 0 ? (gsize)st.st_size + 1 : 256;
    if (cap < 256) {
        cap = 256;
    }
    char *target = NULL;
    ssize_t length = -1;
    for (;;) {
        g_free(target);
        target = g_malloc(cap + 1);
        length = readlink(src, target, cap);
        if (length < 0) {
            int saved = errno;
            g_free(target);
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                        "Cannot read link %s: %s", src, g_strerror(saved));
            return FALSE;
        }
        if ((gsize)length < cap) {
            break;
        }
        cap *= 2;
        if (cap > (gsize)1 << 20) {
            g_free(target);
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "Symlink target too long: %s", src);
            return FALSE;
        }
    }
    target[length] = '\0';
    if (symlink(target, dst) != 0) {
        int saved = errno;
        g_free(target);
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create link %s: %s", dst, g_strerror(saved));
        return FALSE;
    }
    g_free(target);
    return TRUE;
}

static gboolean copy_tree(const char *src, const char *dst, GError **error) {
    GError *local = NULL;
    GDir *dir = g_dir_open(src, 0, &local);
    if (dir == NULL) {
        g_propagate_error(error, local);
        return FALSE;
    }
    gboolean ok = TRUE;
    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
        char *src_child = g_build_filename(src, name, NULL);
        char *dst_child = g_build_filename(dst, name, NULL);
        GStatBuf st;
        if (g_lstat(src_child, &st) != 0) {
            int saved = errno;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                        "Cannot inspect %s: %s", src_child,
                        g_strerror(saved));
            ok = FALSE;
        } else if (S_ISDIR(st.st_mode)) {
            if (g_mkdir(dst_child, 0755) != 0) {
                int saved = errno;
                g_set_error(error, G_IO_ERROR,
                            g_io_error_from_errno(saved),
                            "Cannot create %s: %s", dst_child,
                            g_strerror(saved));
                ok = FALSE;
            } else if (!copy_tree(src_child, dst_child, error)) {
                ok = FALSE;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (!copy_regular_file(src_child, dst_child, st.st_mode,
                                   error)) {
                ok = FALSE;
            }
        } else if (S_ISLNK(st.st_mode)) {
            if (!copy_symlink_file(src_child, dst_child, st, error)) {
                ok = FALSE;
            }
        } else {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                        "Unsupported file type in project: %s", src_child);
            ok = FALSE;
        }
        g_free(src_child);
        g_free(dst_child);
        if (!ok) {
            break;
        }
    }
    g_dir_close(dir);
    return ok;
}

gboolean rh_project_import(const char *source, const char *workspace,
                           const char *name, char **out_project_dir,
                           GError **error) {
    if (out_project_dir != NULL) {
        *out_project_dir = NULL;
    }
    if (source == NULL || source[0] == '\0' ||
        workspace == NULL || workspace[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Source and workspace folders are required");
        return FALSE;
    }
    if (name == NULL || !rh_fileops_validate_name(name, error)) {
        if (error != NULL && *error == NULL) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Invalid project name: name is required");
        }
        return FALSE;
    }
    if (!g_file_test(workspace, G_FILE_TEST_IS_DIR)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "Workspace folder does not exist");
        return FALSE;
    }
    GStatBuf src_st;
    if (g_lstat(source, &src_st) != 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot open project folder %s: %s", source,
                    g_strerror(saved));
        return FALSE;
    }
    if (!S_ISDIR(src_st.st_mode)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                    "Import source must be a folder: %s", source);
        return FALSE;
    }
    char *ws = g_canonicalize_filename(workspace, NULL);
    char *src = g_canonicalize_filename(source, NULL);
    char *target = g_build_filename(ws, name, NULL);
    char *target_lexical = g_canonicalize_filename(target, NULL);
    GStatBuf exists;
    if (g_lstat(target, &exists) == 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                    "A file or folder named '%s' already exists", name);
        g_free(ws);
        g_free(src);
        g_free(target);
        g_free(target_lexical);
        return FALSE;
    }
    if (rh_fileops_path_within(src, target_lexical)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Cannot import a project folder into itself");
        g_free(ws);
        g_free(src);
        g_free(target);
        g_free(target_lexical);
        return FALSE;
    }
    g_free(target_lexical);
    if (!rh_fileops_create_dir(target, error)) {
        g_free(ws);
        g_free(src);
        g_free(target);
        return FALSE;
    }
    gboolean ok = copy_tree(src, target, error);
    if (!ok) {
        GError *ignored = NULL;
        rh_fileops_delete(target, &ignored);
        g_clear_error(&ignored);
    } else if (out_project_dir != NULL) {
        *out_project_dir = g_canonicalize_filename(target, NULL);
    }
    g_free(ws);
    g_free(src);
    g_free(target);
    return ok;
}


gboolean rh_project_convert_to_gradle(const char *folder, GError **error) {
    if (folder == NULL || folder[0] == '\0' ||
        !g_file_test(folder, G_FILE_TEST_IS_DIR)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "Project folder does not exist");
        return FALSE;
    }
    if (rh_project_is_gradle(folder)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                    "Folder is already a Gradle project");
        return FALSE;
    }
    char *canonical = g_canonicalize_filename(folder, NULL);
    char *base = g_path_get_basename(canonical);
    if (base == NULL || base[0] == '\0') {
        g_free(base);
        free(canonical);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Cannot determine project name");
        return FALSE;
    }
    char *escaped_name = escape_gradle(base);
    char *settings = g_strdup_printf("rootProject.name = '%s'\n",
                                     escaped_name);
    char *settings_path = g_build_filename(canonical, "settings.gradle", NULL);
    gboolean ok = write_text(settings_path, settings, error);
    g_free(settings_path);
    g_free(settings);
    g_free(escaped_name);

    char *legacy_src = g_build_filename(canonical, "src", NULL);
    char *main_java = g_build_filename(canonical, "src", "main", "java", NULL);
    gboolean use_legacy = g_file_test(legacy_src, G_FILE_TEST_IS_DIR) &&
                          !g_file_test(main_java, G_FILE_TEST_IS_DIR);
    if (ok) {
        char *build = use_legacy
            ? g_strdup(
                  "plugins {\n"
                  "    id 'java'\n"
                  "}\n\n"
                  "group = 'org.example'\n"
                  "version = '0.1.0'\n\n"
                  "repositories {\n"
                  "    mavenCentral()\n"
                  "}\n\n"
                  "sourceSets {\n"
                  "    main {\n"
                  "        java {\n"
                  "            srcDirs = ['src']\n"
                  "        }\n"
                  "    }\n"
                  "}\n")
            : g_strdup(
                  "plugins {\n"
                  "    id 'java'\n"
                  "}\n\n"
                  "group = 'org.example'\n"
                  "version = '0.1.0'\n\n"
                  "repositories {\n"
                  "    mavenCentral()\n"
                  "}\n");
        char *build_path = g_build_filename(canonical, "build.gradle", NULL);
        ok = write_text(build_path, build, error);
        g_free(build_path);
        g_free(build);
    }
    if (ok && !use_legacy) {
        ok = ensure_dir(main_java, error);
    }
    char *test_java = g_build_filename(canonical, "src", "test", "java", NULL);
    if (ok) {
        ok = ensure_dir(test_java, error);
    }
    g_free(test_java);
    g_free(main_java);
    g_free(legacy_src);

    /* Eclipse metadata makes the converted folder importable in both IDEs. */
    char *project_xml = g_build_filename(canonical, ".project", NULL);
    if (ok && !g_file_test(project_xml, G_FILE_TEST_IS_REGULAR)) {
        char *escaped = escape_xml(base);
        char *xml = g_strdup_printf(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<projectDescription>\n"
            "\t<name>%s</name>\n"
            "\t<comment></comment>\n"
            "\t<projects></projects>\n"
            "\t<buildSpec>\n"
            "\t\t<buildCommand>\n"
            "\t\t\t<name>org.eclipse.jdt.core.javabuilder</name>\n"
            "\t\t\t<arguments></arguments>\n"
            "\t\t</buildCommand>\n"
            "\t</buildSpec>\n"
            "\t<natures>\n"
            "\t\t<nature>org.eclipse.jdt.core.javanature</nature>\n"
            "\t</natures>\n"
            "</projectDescription>\n",
            escaped);
        ok = write_text(project_xml, xml, error);
        g_free(xml);
        g_free(escaped);
    }
    g_free(project_xml);
    char *classpath = g_build_filename(canonical, ".classpath", NULL);
    if (ok && !g_file_test(classpath, G_FILE_TEST_IS_REGULAR)) {
        const char *xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<classpath>\n"
            "\t<classpathentry kind=\"src\" path=\"src/main/java\"/>\n"
            "\t<classpathentry kind=\"src\" path=\"src/test/java\"/>\n"
            "\t<classpathentry kind=\"con\" path=\"org.eclipse.jdt.launching.JRE_CONTAINER\"/>\n"
            "\t<classpathentry kind=\"output\" path=\"bin\"/>\n"
            "</classpath>\n";
        ok = write_text(classpath, xml, error);
    }
    g_free(classpath);
    g_free(base);
    free(canonical);
    return ok;
}
