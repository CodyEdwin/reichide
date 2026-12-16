/*
 * reichide engine — Json utilities.
 *
 * Responsibility: the single place where Gson is configured and where
 * defensive accessors for JsonObject parameters live. Keeping Gson isolated
 * here means protocol classes never depend on Gson details and can be tested
 * with plain JSON strings.
 */
package org.reicharch.ide.engine.util;

import com.google.gson.Gson;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonSyntaxException;

import java.util.ArrayList;
import java.util.List;

/** JSON helpers shared by protocol, Gradle and agent code. */
public final class Json {
    // serializeNulls keeps JSON-RPC "result": null members (for example ACP
    // fs/write_text_file responses); Gson otherwise drops JsonNull properties.
    public static final Gson GSON = new GsonBuilder()
            .disableHtmlEscaping()
            .serializeNulls()
            .create();

    private Json() {
        // static utility class
    }

    /** Parse one complete JSON value, rejecting trailing garbage. */
    public static JsonElement parse(String text) throws JsonSyntaxException {
        if (text == null || text.trim().isEmpty()) {
            throw new JsonSyntaxException("empty JSON");
        }
        JsonElement element = GSON.fromJson(text, JsonElement.class);
        if (element == null) {
            throw new JsonSyntaxException("empty JSON");
        }
        return element;
    }

    /** Serialize a value to a compact single-line JSON string. */
    public static String compact(JsonElement element) {
        return GSON.toJson(element == null ? com.google.gson.JsonNull.INSTANCE : element);
    }

    public static JsonObject object() {
        return new JsonObject();
    }

    public static JsonArray array() {
        return new JsonArray();
    }

    public static String stringOr(JsonObject obj, String key, String fallback) {
        if (obj == null || !obj.has(key) || obj.get(key).isJsonNull()) {
            return fallback;
        }
        JsonElement value = obj.get(key);
        return value.isJsonPrimitive() ? value.getAsString() : fallback;
    }

    public static String requireString(JsonObject obj, String key) {
        String value = stringOr(obj, key, null);
        if (value == null) {
            throw new IllegalArgumentException("missing string parameter: " + key);
        }
        return value;
    }

    public static boolean boolOr(JsonObject obj, String key, boolean fallback) {
        if (obj == null || !obj.has(key) || obj.get(key).isJsonNull()) {
            return fallback;
        }
        try {
            return obj.get(key).getAsBoolean();
        } catch (RuntimeException e) {
            return fallback;
        }
    }

    public static int intOr(JsonObject obj, String key, int fallback) {
        if (obj == null || !obj.has(key) || obj.get(key).isJsonNull()) {
            return fallback;
        }
        try {
            return obj.get(key).getAsInt();
        } catch (RuntimeException e) {
            return fallback;
        }
    }

    /** Return string elements of an array parameter; non-strings are rejected. */
    public static List<String> stringList(JsonObject obj, String key) {
        List<String> result = new ArrayList<>();
        if (obj == null || !obj.has(key) || obj.get(key).isJsonNull()) {
            return result;
        }
        JsonElement element = obj.get(key);
        if (!element.isJsonArray()) {
            throw new IllegalArgumentException("parameter '" + key + "' must be an array");
        }
        JsonArray array = element.getAsJsonArray();
        for (JsonElement item : array) {
            if (item == null || !item.isJsonPrimitive() || !item.getAsJsonPrimitive().isString()) {
                throw new IllegalArgumentException("parameter '" + key + "' must contain strings");
            }
            result.add(item.getAsString());
        }
        return result;
    }
}
