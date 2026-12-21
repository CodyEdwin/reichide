# reichide — build, test and install the native GTK4 IDE + Java engine.
#
# Modular packages:
#   src/core/     pure C core modules (util, settings, workspace, syntax)
#   src/engine/   C client for the headless Java engine
#   src/ui/       GTK4 UI modules (theme, editor, project_tree, settings_dialog, app)
#   engine/src/   Java engine packages (protocol, gradle, util)
#   tests/        C unit/integration tests; engine/tests/ Java test suite
#   packaging/    desktop entry and icon assets
VERSION := 0.33.0
PREFIX ?= /usr/local
DESTDIR ?=

PKGS := gtk4 json-glib-1.0 gio-unix-2.0 vterm
CC ?= cc
CFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra -Wno-unused-parameter -Werror
CPPFLAGS += -Iinclude $(shell pkg-config --cflags $(PKGS)) -D_GNU_SOURCE -DRH_VERSION=\"$(VERSION)\"
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lutil -lz

BUILD := build
BIN := $(BUILD)/reichide

# Locate a JDK and the installed Gradle Tooling API. The engine itself only
# needs gson at runtime; the Tooling API jars are loaded by BackendLoader from
# the user's selected Gradle installation (compiled against the local one).
# Always use Eclipse Temurin for JDK tooling: JDK 21 is compatible with Gradle.
JAVA_HOME ?= $(shell if [ -x /opt/temurin/jdk-21/bin/javac ]; then echo /opt/temurin/jdk-21; elif [ -n "$$JAVA_HOME" ]; then echo "$$JAVA_HOME"; elif [ -x /usr/lib/jvm/java-21-openjdk-arm64/bin/javac ]; then echo /usr/lib/jvm/java-21-openjdk-arm64; elif [ -x /usr/lib/jvm/java-1.21.0-openjdk-arm64/bin/javac ]; then echo /usr/lib/jvm/java-1.21.0-openjdk-arm64; fi)
JAVAC ?= $(if $(JAVA_HOME),$(JAVA_HOME)/bin/javac,javac)
JAVA ?= $(if $(JAVA_HOME),$(JAVA_HOME)/bin/java,java)
JAR ?= $(if $(JAVA_HOME),$(JAVA_HOME)/bin/jar,jar)
GRADLE_HOME ?= $(shell for d in $$HOME/.gradle/wrapper/dists/gradle-*-bin/*/gradle-*; do [ -f "$$d/bin/gradle" ] && echo "$$d"; done | sort -V | tail -1)
TOOLING_JAR ?= $(firstword $(wildcard $(GRADLE_HOME)/lib/gradle-tooling-api-[0-9]*.jar))
GSON_JAR := engine/lib/gson-2.10.jar
ENGINE_CLASSES := $(BUILD)/engine-classes
ENGINE_JAR := $(BUILD)/reichide-engine.jar
ENGINE_JAVA_SRCS := $(shell find engine/src/main/java -name '*.java')
ENGINE_TEST_SRCS := $(shell find engine/tests -name '*.java')
CORE_SRCS := src/core/util.c src/core/settings.c src/core/workspace.c src/core/syntax.c src/core/textpos.c src/core/search.c src/core/textedit.c src/core/fuzzy.c src/core/argv.c src/core/run_configs.c src/core/fileops.c src/core/project.c src/core/projects.c src/core/pty.c src/core/snippet.c \
             src/core/markdown.c src/core/word_completion.c src/core/javasource.c src/core/javagen.c src/core/tasks.c src/core/cleanup.c src/core/diff.c src/core/session.c src/core/history.c src/core/keymap.c src/core/zip.c src/core/multicursor.c src/core/junit_results.c src/core/templates.c src/core/java_runs.c src/core/formatter_profile.c src/core/textpatch.c
HEADERS := $(shell find include -name '*.h')
APP_SRCS := $(CORE_SRCS) src/engine/engine.c \
            src/ui/theme.c src/ui/editor.c src/ui/project_tree.c \
            src/ui/project_selector.c src/ui/file_chooser.c \
            src/ui/workspace_launcher.c src/ui/new_project_dialog.c src/ui/new_java_dialog.c src/ui/keybindings_dialog.c \
            src/ui/import_project_dialog.c \
            src/ui/settings_dialog.c src/ui/run_configs_dialog.c src/ui/java_runs_dialog.c src/ui/refactor_preview.c src/ui/quick_pick.c src/ui/quick_open.c src/ui/search_panel.c src/ui/problems_panel.c src/ui/diff_dialog.c src/ui/jar_viewer.c src/ui/junit_results_dialog.c src/ui/debug_panel.c src/ui/outline_panel.c src/ui/tasks_panel.c src/ui/tests_panel.c src/ui/lsp_bridge.c src/ui/agent_panel.c src/ui/terminal_panel.c src/ui/find_replace.c src/ui/app.c src/main.c
APP_OBJS := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(APP_SRCS))
CORE_TEST_NAMES := util settings workspace syntax textpos search textedit fuzzy argv run_configs fileops project projects pty snippet markdown word_completion javasource javagen tasks cleanup diff session history keymap zip multicursor junit_results templates java_runs formatter_profile textpatch
CORE_TEST_BINS := $(addprefix $(BUILD)/test_,$(CORE_TEST_NAMES))
TEST_BINS := $(CORE_TEST_BINS) $(BUILD)/test_engine_client

.PHONY: all version clean test smoke install
all: $(BIN) $(ENGINE_JAR)

version:
	@echo $(VERSION)

$(BUILD)/obj/%.o: src/%.c Makefile $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -c $< -o $@

$(BIN): $(APP_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WARNINGS) -o $@ $(APP_OBJS) $(LDLIBS)

# ---- Java engine ---------------------------------------------------------

$(ENGINE_CLASSES)/.stamp: $(ENGINE_JAVA_SRCS) $(GSON_JAR) Makefile
	@mkdir -p $(ENGINE_CLASSES)
	@if [ -z "$(TOOLING_JAR)" ]; then \
	  echo "error: Gradle Tooling API jar not found under GRADLE_HOME=$(GRADLE_HOME)" >&2; \
	  echo "hint: set GRADLE_HOME to a Gradle installation" >&2; exit 1; fi
	$(JAVAC) --release 17 -encoding UTF-8 -Xlint:all -Werror \
	  -cp "$(GSON_JAR):$(TOOLING_JAR)" -d $(ENGINE_CLASSES) $(ENGINE_JAVA_SRCS)
	@touch $@

$(ENGINE_JAR): $(ENGINE_CLASSES)/.stamp
	$(JAR) cf $@ -C $(ENGINE_CLASSES) .

$(BUILD)/engine-test-classes/.stamp: $(ENGINE_CLASSES)/.stamp $(ENGINE_TEST_SRCS)
	@mkdir -p $(BUILD)/engine-test-classes
	$(JAVAC) --release 17 -encoding UTF-8 -Xlint:all -Werror \
	  -cp "$(ENGINE_CLASSES):$(GSON_JAR):$(TOOLING_JAR)" \
	  -d $(BUILD)/engine-test-classes $(ENGINE_TEST_SRCS)
	@touch $@

# ---- C tests -------------------------------------------------------------

$(BUILD)/test_%: tests/test_%.c $(CORE_SRCS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ $< $(CORE_SRCS) $(LDLIBS)

$(BUILD)/test_engine_client: tests/test_engine_client.c src/engine/engine.c src/core/util.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ $^ $(LDLIBS)

test: $(TEST_BINS) $(BUILD)/engine-test-classes/.stamp
	@status=0; \
	for t in $(TEST_BINS); do \
	  echo "== $$t =="; \
	  if [ "$$t" = "$(BUILD)/test_engine_client" ]; then \
	    REICHIDE_ENGINE_CLASSPATH="$(CURDIR)/$(ENGINE_CLASSES):$(CURDIR)/$(GSON_JAR)" $$t || status=1; \
	  else \
	    $$t || status=1; \
	  fi; \
	done; \
	echo "== Java engine tests =="; \
	$(JAVA) -cp "$(BUILD)/engine-test-classes:$(ENGINE_CLASSES):$(GSON_JAR)" \
	  org.reicharch.ide.engine.EngineTests || status=1; \
	exit $$status

smoke: $(BIN) $(ENGINE_CLASSES)/.stamp
	REICHIDE_ENGINE_CLASSPATH="$(CURDIR)/$(ENGINE_CLASSES):$(CURDIR)/$(GSON_JAR)" \
	  $(BIN) --smoke

# ---- install -------------------------------------------------------------
# Standard FHS layout. Engine jar + gson live under $(PREFIX)/lib/reichide,
# matching rh_engine_default_classpath() in src/engine/engine.c.
install: all
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/reichide
	install -Dm644 $(ENGINE_JAR) $(DESTDIR)$(PREFIX)/lib/reichide/reichide-engine.jar
	install -Dm644 $(GSON_JAR) $(DESTDIR)$(PREFIX)/lib/reichide/gson-2.10.jar
	install -Dm644 packaging/reichide.desktop $(DESTDIR)$(PREFIX)/share/applications/reichide.desktop
	install -Dm644 packaging/reichide.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/reichide.svg
	install -Dm644 packaging/reichide.svg $(DESTDIR)$(PREFIX)/share/pixmaps/reichide.svg
	sed -i 's/@VERSION@/$(VERSION)/g' $(DESTDIR)$(PREFIX)/share/applications/reichide.desktop

clean:
	rm -rf $(BUILD)
