/*
 * reichide/tests/test_project.c — unit tests for core/project.c.
 */
#include "reichide/core/project.h"

#include "reichide/core/fileops.h"
#include "reichide/core/util.h"

#include "rh_test.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

static char *read_text(const char *path) {
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL)) {
        return g_strdup("");
    }
    return data;
}

static void test_validation(void) {
    GError *error = NULL;
    RH_CHECK(rh_project_validate_package("com.example.app", FALSE, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_project_validate_package("", TRUE, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_project_validate_package("", FALSE, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_package("com..app", TRUE, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_package("1bad", TRUE, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_package("com.class", TRUE, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_package("com.example-app", TRUE, &error));
    g_clear_error(&error);
    RH_CHECK(rh_project_validate_class_name("Main", &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_project_validate_class_name("1Main", &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_class_name("class", &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_validate_class_name("", &error));
    g_clear_error(&error);
    RH_CHECK_STR_EQ(rh_project_kind_label(RH_PROJECT_GRADLE_APP),
                    "Gradle Java Application");
    RH_CHECK_STR_EQ(rh_project_kind_label(RH_PROJECT_GRADLE_LIBRARY),
                    "Gradle Java Library");
    RH_CHECK_STR_EQ(rh_project_kind_label(RH_PROJECT_PLAIN_JAVA),
                    "Plain Java Project");
}

static void test_create_gradle_app(void) {
    char *parent = g_dir_make_tmp("rh-project-app-XXXXXX", NULL);
    RH_CHECK(parent != NULL);
    GError *error = NULL;
    char *project_dir = NULL;
    RH_CHECK(rh_project_create(parent, "HelloWorld", RH_PROJECT_GRADLE_APP,
                               "com.example.hello", "App", TRUE,
                               &project_dir, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(project_dir != NULL);
    RH_CHECK(g_file_test(project_dir, G_FILE_TEST_IS_DIR));
    RH_CHECK(rh_project_is_gradle(project_dir));

    char *settings = g_build_filename(project_dir, "settings.gradle", NULL);
    char *text = read_text(settings);
    RH_CHECK(strstr(text, "rootProject.name = 'HelloWorld'") != NULL);
    g_free(text);
    char *build = g_build_filename(project_dir, "build.gradle", NULL);
    text = read_text(build);
    RH_CHECK(strstr(text, "id 'application'") != NULL);
    RH_CHECK(strstr(text, "mainClass = 'com.example.hello.App'") != NULL);
    RH_CHECK(strstr(text, "group = 'com.example.hello'") != NULL);
    g_free(text);
    char *source = g_build_filename(project_dir, "src", "main", "java",
                                    "com", "example", "hello", "App.java", NULL);
    text = read_text(source);
    RH_CHECK(strstr(text, "package com.example.hello;") != NULL);
    RH_CHECK(strstr(text, "public class App") != NULL);
    RH_CHECK(strstr(text, "Hello from HelloWorld!") != NULL);
    g_free(text);
    char *test_dir = g_build_filename(project_dir, "src", "test", "java", NULL);
    RH_CHECK(g_file_test(test_dir, G_FILE_TEST_IS_DIR));
    g_free(test_dir);

    char *again = NULL;
    RH_CHECK(!rh_project_create(parent, "HelloWorld", RH_PROJECT_GRADLE_APP,
                                "com.example.hello", "App", TRUE, &again,
                                &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);
    g_free(again);

    GError *ignored = NULL;
    rh_fileops_delete(project_dir, &ignored);
    g_clear_error(&ignored);
    g_free(source);
    g_free(build);
    g_free(settings);
    g_free(project_dir);
    g_rmdir(parent);
    g_free(parent);
}

static void test_create_gradle_library(void) {
    char *parent = g_dir_make_tmp("rh-project-lib-XXXXXX", NULL);
    RH_CHECK(parent != NULL);
    GError *error = NULL;
    char *project_dir = NULL;
    RH_CHECK(rh_project_create(parent, "CoolLib", RH_PROJECT_GRADLE_LIBRARY,
                               "", "Greeter", TRUE, &project_dir, &error));
    RH_CHECK(error == NULL);
    char *build = g_build_filename(project_dir, "build.gradle", NULL);
    char *text = read_text(build);
    RH_CHECK(strstr(text, "id 'java-library'") != NULL);
    RH_CHECK(strstr(text, "group = 'org.example'") != NULL);
    g_free(text);
    char *source = g_build_filename(project_dir, "src", "main", "java",
                                    "Greeter.java", NULL);
    text = read_text(source);
    RH_CHECK(strstr(text, "package ") == NULL);
    RH_CHECK(strstr(text, "public final class Greeter") != NULL);
    RH_CHECK(strstr(text, "public String greet()") != NULL);
    g_free(text);
    char *settings = g_build_filename(project_dir, "settings.gradle", NULL);
    text = read_text(settings);
    RH_CHECK(strstr(text, "rootProject.name = 'CoolLib'") != NULL);
    g_free(text);
    GError *ignored = NULL;
    rh_fileops_delete(project_dir, &ignored);
    g_clear_error(&ignored);
    g_free(source);
    g_free(settings);
    g_free(build);
    g_free(project_dir);
    g_rmdir(parent);
    g_free(parent);
}

static void test_create_plain_and_validation(void) {
    char *parent = g_dir_make_tmp("rh-project-plain-XXXXXX", NULL);
    RH_CHECK(parent != NULL);
    GError *error = NULL;
    char *project_dir = NULL;
    RH_CHECK(rh_project_create(parent, "Plain App", RH_PROJECT_PLAIN_JAVA,
                               "org.demo", "Main", TRUE, &project_dir,
                               &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_project_is_gradle(project_dir));
    char *project_xml = g_build_filename(project_dir, ".project", NULL);
    char *text = read_text(project_xml);
    RH_CHECK(strstr(text, "<name>Plain App</name>") != NULL);
    RH_CHECK(strstr(text, "org.eclipse.jdt.core.javanature") != NULL);
    g_free(text);
    char *classpath = g_build_filename(project_dir, ".classpath", NULL);
    text = read_text(classpath);
    RH_CHECK(strstr(text, "kind=\"src\" path=\"src\"") != NULL);
    g_free(text);
    char *source = g_build_filename(project_dir, "src", "org", "demo",
                                    "Main.java", NULL);
    text = read_text(source);
    RH_CHECK(strstr(text, "package org.demo;") != NULL);
    RH_CHECK(strstr(text, "public static void main(String[] args)") != NULL);
    g_free(text);

    char *no_sample = NULL;
    RH_CHECK(rh_project_create(parent, "Bare", RH_PROJECT_PLAIN_JAVA, "",
                               "Main", FALSE, &no_sample, &error));
    RH_CHECK(error == NULL);
    char *no_source = g_build_filename(no_sample, "src", "Main.java", NULL);
    RH_CHECK(!g_file_test(no_source, G_FILE_TEST_EXISTS));
    g_free(no_source);
    GError *ignored = NULL;
    rh_fileops_delete(project_dir, &ignored);
    rh_fileops_delete(no_sample, &ignored);
    g_clear_error(&ignored);

    RH_CHECK(!rh_project_create(parent, "bad/name", RH_PROJECT_GRADLE_APP,
                                "", "Main", TRUE, NULL, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_create(parent, "BadPkg", RH_PROJECT_GRADLE_APP,
                                "com.class", "Main", TRUE, NULL, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_project_create(parent, "BadClass", RH_PROJECT_GRADLE_APP,
                                "com.example", "1Bad", TRUE, NULL, &error));
    g_clear_error(&error);
    char *missing = g_build_filename(parent, "missing", NULL);
    RH_CHECK(!rh_project_create(missing, "Proj", RH_PROJECT_GRADLE_APP, "",
                                "Main", TRUE, NULL, &error));
    g_clear_error(&error);

    g_free(missing);
    g_free(no_sample);
    g_free(source);
    g_free(classpath);
    g_free(project_xml);
    g_free(project_dir);
    g_rmdir(parent);
    g_free(parent);
}


static void test_import_project(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-project-import-XXXXXX", &error);
    RH_CHECK(root != NULL);
    char *src = g_build_filename(root, "Original", NULL);
    char *ws = g_build_filename(root, "workspace", NULL);
    RH_CHECK(g_mkdir(src, 0755) == 0);
    RH_CHECK(g_mkdir(ws, 0755) == 0);
    rh_test_write(src, "settings.gradle", "rootProject.name = 'Original'\n");
    rh_test_write(src, "build.gradle", "plugins { id 'java' }\n");
    rh_test_write(src, "src/main/java/demo/App.java",
                  "package demo;\nclass App {}\n");
    rh_test_write(src, "bin/tool.sh", "#!/bin/sh\nexit 0\n");
    char *script = g_build_filename(src, "bin", "tool.sh", NULL);
    RH_CHECK(g_chmod(script, 0755) == 0);
    char *link_path = g_build_filename(src, "build.gradle", NULL);
    char *alias = g_build_filename(src, "build-link", NULL);
    RH_CHECK(symlink("build.gradle", alias) == 0);
    char *binary = g_build_filename(src, "data.bin", NULL);
    const char raw[] = {'A', '\0', 'B', '\0', 'C'};
    RH_CHECK(g_file_set_contents(binary, raw, sizeof(raw), NULL));

    char *imported = NULL;
    RH_CHECK(rh_project_import(src, ws, "Imported", &imported, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(imported != NULL);
    char *expected = g_build_filename(ws, "Imported", NULL);
    RH_CHECK_STR_EQ(imported, expected);
    RH_CHECK(rh_project_is_gradle(imported));
    char *settings = g_build_filename(imported, "settings.gradle", NULL);
    char *text = read_text(settings);
    RH_CHECK(strstr(text, "rootProject.name = 'Original'") != NULL);
    g_free(text);
    char *source = g_build_filename(imported, "src", "main", "java", "demo",
                                    "App.java", NULL);
    text = read_text(source);
    RH_CHECK(strstr(text, "package demo;") != NULL);
    g_free(text);
    char *data = NULL;
    gsize data_len = 0;
    char *imported_data = g_build_filename(imported, "data.bin", NULL);
    RH_CHECK(g_file_get_contents(imported_data, &data, &data_len, NULL));
    g_free(imported_data);
    RH_CHECK_INT_EQ(data_len, sizeof(raw));
    RH_CHECK(data[0] == 'A' && data[1] == '\0' && data[2] == 'B');
    g_free(data);
    char *imported_script = g_build_filename(imported, "bin", "tool.sh", NULL);
    GStatBuf st;
    RH_CHECK(g_lstat(imported_script, &st) == 0);
    RH_CHECK((st.st_mode & 0111) != 0);
    char *copied_alias = g_build_filename(imported, "build-link", NULL);
    RH_CHECK(g_lstat(copied_alias, &st) == 0);
    RH_CHECK(S_ISLNK(st.st_mode));
    char target[64];
    ssize_t n = readlink(copied_alias, target, sizeof(target) - 1);
    RH_CHECK(n > 0);
    target[n] = '\0';
    RH_CHECK_STR_EQ(target, "build.gradle");

    /* Existing destination is never overwritten. */
    error = NULL;
    char *again = NULL;
    RH_CHECK(!rh_project_import(src, ws, "Imported", &again, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);
    RH_CHECK(again == NULL);

    /* Invalid names / missing source / file source / self-nesting. */
    error = NULL;
    RH_CHECK(!rh_project_import(src, ws, "bad/name", &again, &error));
    RH_CHECK(error != NULL &&
             error->code == G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);
    char *missing = g_build_filename(root, "missing", NULL);
    RH_CHECK(!rh_project_import(missing, ws, "X", &again, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    char *plain = g_build_filename(root, "plain.txt", NULL);
    RH_CHECK(g_file_set_contents(plain, "x", 1, NULL));
    RH_CHECK(!rh_project_import(plain, ws, "X", &again, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    /* Destination inside source is rejected and leaves no directory behind. */
    error = NULL;
    RH_CHECK(!rh_project_import(root, root, "copy", &again, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    char *nested = g_build_filename(root, "copy", NULL);
    RH_CHECK(!g_file_test(nested, G_FILE_TEST_EXISTS));

    GError *ignored = NULL;
    rh_fileops_delete(imported, &ignored);
    g_clear_error(&ignored);
    g_free(nested);
    g_free(plain);
    g_free(missing);
    g_free(copied_alias);
    g_free(imported_script);
    g_free(binary);
    g_free(alias);
    g_free(link_path);
    g_free(script);
    g_free(source);
    g_free(settings);
    g_free(expected);
    g_free(imported);
    g_free(ws);
    g_free(src);
    rh_test_remove_tree(root);
    g_free(root);
}

static void test_convert_to_gradle(void) {
    char *parent = g_dir_make_tmp("rh-convert-gradle-XXXXXX", NULL);
    RH_CHECK(parent != NULL);
    GError *error = NULL;
    char *project_dir = NULL;
    RH_CHECK(rh_project_create(parent, "Legacy App", RH_PROJECT_PLAIN_JAVA,
                               "org.demo", "Main", TRUE, &project_dir,
                               &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_project_is_gradle(project_dir));
    /* Plain project has src/Main.java (legacy layout) and Eclipse metadata. */
    RH_CHECK(rh_project_convert_to_gradle(project_dir, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_project_is_gradle(project_dir));
    char *build = g_build_filename(project_dir, "build.gradle", NULL);
    char *text = read_text(build);
    RH_CHECK(strstr(text, "id 'java'") != NULL);
    RH_CHECK(strstr(text, "srcDirs = ['src']") != NULL);
    g_free(text);
    char *settings = g_build_filename(project_dir, "settings.gradle", NULL);
    text = read_text(settings);
    RH_CHECK(strstr(text, "rootProject.name = 'Legacy App'") != NULL);
    g_free(text);
    char *test_dir = g_build_filename(project_dir, "src", "test", "java", NULL);
    RH_CHECK(g_file_test(test_dir, G_FILE_TEST_IS_DIR));
    g_free(test_dir);

    error = NULL;
    RH_CHECK(!rh_project_convert_to_gradle(project_dir, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);
    error = NULL;
    RH_CHECK(!rh_project_convert_to_gradle("/nonexistent-rh-convert", &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    GError *ignored = NULL;
    rh_fileops_delete(project_dir, &ignored);
    g_clear_error(&ignored);
    g_free(build);
    g_free(settings);
    g_free(project_dir);
    g_rmdir(parent);
    g_free(parent);
}

RH_TEST_MAIN("project", {
    RH_RUN(test_validation);
    RH_RUN(test_create_gradle_app);
    RH_RUN(test_create_gradle_library);
    RH_RUN(test_create_plain_and_validation);
    RH_RUN(test_import_project);
    RH_RUN(test_convert_to_gradle);
})
