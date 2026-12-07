#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <grp.h>
#include <inttypes.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
// Simple option parser

typedef struct {
  uint8_t is_supported;
  uint8_t requires_value;
  uint8_t is_present;
  char* value;
} simple_option_parser_option_t;
#define simple_option_parser_declare(option_array_name) simple_option_parser_option_t option_array_name[256] = { 0 }
#define simple_option_parser_set_option(option_array, option_character, requires_value_flag) \
  option_array[(unsigned char)(option_character)].is_supported = 1; \
  option_array[(unsigned char)(option_character)].requires_value = (requires_value_flag ? 1 : 0); \
  option_array[(unsigned char)(option_character)].is_present = 0; \
  option_array[(unsigned char)(option_character)].value = 0
uint8_t simple_option_parser(uint32_t argument_count, char** argument_values, simple_option_parser_option_t* options, uint32_t* rest_index) {
  uint32_t index;
  char* argument_value;
  simple_option_parser_option_t* option;
  index = 0;
  while (index < argument_count) {
    argument_value = argument_values[index];
    if (argument_value[0] == '-' && argument_value[1] == '-' && !argument_value[2]) {
      index += 1;
      break;
    };
    if (argument_value[0] != '-' || !argument_value[1] || argument_value[2]) {
      break;
    };
    option = options + (unsigned char)argument_value[1];
    if (!option->is_supported) {
      break;
    };
    option->is_present = 1;
    index += 1;
    if (option->requires_value) {
      if (index == argument_count) {
        return 0;
      };
      option->value = argument_values[index];
      index += 1;
    };
  };
  *rest_index = index;
  return 1;
}

#define permissions_status_success 0
#define permissions_status_input 1
#define permissions_status_memory 2
#define permissions_status_system 3
#define permissions_file_mask 0777u
#define permissions_directory_shift 9
#define permissions_directory_mask (permissions_file_mask << permissions_directory_shift)
#define permissions_owner_mask (1u << 18)
#define permissions_group_mask (1u << 19)
#define permissions_all_mask (permissions_file_mask | permissions_directory_mask | permissions_owner_mask | permissions_group_mask)
#define permissions_skip_space(cursor) ((cursor) += strspn((cursor), " \t\r\n"))
typedef int status_t;
struct permissions_declaration {
  char *owner;
  char *group;
  uid_t owner_id;
  gid_t group_id;
  uint32_t resolved;
  uint32_t properties;
  uint32_t modes;
  uint32_t exception;
  uint8_t recursive;
};
struct permissions_selector {
  char *text;
  struct permissions_selector *next;
};
struct permissions_rule {
  struct permissions_selector *selectors;
  struct permissions_declaration declaration;
  struct permissions_rule *children;
  struct permissions_rule *next;
};
struct permissions_path {
  char *storage;
  char **components;
  size_t count;
  size_t capacity;
};
struct permissions_exception {
  struct permissions_path pattern;
  uint32_t mask;
  uint8_t recursive;
  struct permissions_exception *next;
};
struct permissions_execution {
  struct permissions_declaration *declaration;
  struct permissions_path *selection;
  struct permissions_exception *exceptions;
  uint8_t traverse;
  uint8_t dry_run;
};

// Sheet parsing
status_t permissions_expect(char **cursor, char character) {
  permissions_skip_space(*cursor);
  if (**cursor != character) return permissions_status_input;
  *cursor += 1;
  return permissions_status_success;
}
status_t permissions_hexadecimal(char **cursor, uint32_t *value) {
  uint8_t index;
  uint8_t character;
  *value = 0;
  for (index = 0; index < 4; index += 1) {
    character = **cursor;
    if (character >= '0' && character <= '9') character -= '0';
    else if (character >= 'a' && character <= 'f') character = character - 'a' + 10;
    else if (character >= 'A' && character <= 'F') character = character - 'A' + 10;
    else return permissions_status_input;
    *value = (*value << 4) | character;
    *cursor += 1;
  }
  return permissions_status_success;
}
status_t permissions_string(char **cursor, char **value) {
  char *source;
  char *target;
  uint32_t character;
  uint32_t low;
  status_t status;
  status = permissions_expect(cursor, '"');
  if (status) return status;
  source = *cursor;
  target = source;
  *value = target;
  while (*source && *source != '"') {
    if (*source != '\\') {
      if ((unsigned char)*source < 32) return permissions_status_input;
      *target = *source;
      target += 1;
      source += 1;
      continue;
    }
    source += 1;
    if (!*source) return permissions_status_input;
    switch (*source) {
      case '"': case '\\': case '/': *target = *source; break;
      case 'b': *target = '\b'; break;
      case 'f': *target = '\f'; break;
      case 'n': *target = '\n'; break;
      case 'r': *target = '\r'; break;
      case 't': *target = '\t'; break;
      case 'u':
        source += 1;
        status = permissions_hexadecimal(&source, &character);
        if (status) return status;
        if (character >= 0xd800 && character <= 0xdbff) {
          if (source[0] != '\\' || source[1] != 'u') return permissions_status_input;
          source += 2;
          status = permissions_hexadecimal(&source, &low);
          if (status) return status;
          if (low < 0xdc00 || low > 0xdfff) return permissions_status_input;
          character = 0x10000 + ((character - 0xd800) << 10) + low - 0xdc00;
        } else if (!character || (character >= 0xdc00 && character <= 0xdfff))
          return permissions_status_input;
        if (character < 0x80) {
          *target = character;
          target += 1;
        } else if (character < 0x800) {
          *target = 0xc0 | (character >> 6);
          *(target + 1) = 0x80 | (character & 0x3f);
          target += 2;
        } else if (character < 0x10000) {
          *target = 0xe0 | (character >> 12);
          *(target + 1) = 0x80 | ((character >> 6) & 0x3f);
          *(target + 2) = 0x80 | (character & 0x3f);
          target += 3;
        } else {
          *target = 0xf0 | (character >> 18);
          *(target + 1) = 0x80 | ((character >> 12) & 0x3f);
          *(target + 2) = 0x80 | ((character >> 6) & 0x3f);
          *(target + 3) = 0x80 | (character & 0x3f);
          target += 4;
        }
        continue;
      default: return permissions_status_input;
    }
    source += 1;
    target += 1;
  }
  if (*source != '"') return permissions_status_input;
  *cursor = source + 1;
  *target = 0;
  return permissions_status_success;
}
status_t permissions_boolean(char **cursor, uint8_t *value) {
  permissions_skip_space(*cursor);
  if (!strncmp(*cursor, "true", 4)) {
    *cursor += 4;
    *value = 1;
  } else if (!strncmp(*cursor, "false", 5)) {
    *cursor += 5;
    *value = 0;
  } else return permissions_status_input;
  return permissions_status_success;
}
uint32_t permissions_mode(char *text, uint8_t directory) {
  uint32_t mode;
  uint32_t part;
  uint8_t index;
  mode = 0;
  for (index = 0; index < 3; index += 1) {
    part = 0;
    while (*text && *text != ',') {
      if (*text == 'r') part |= directory ? 5 : 4;
      else if (*text == 'w') part |= 2;
      else if (*text == 'x') part |= 1;
      text += 1;
    }
    mode |= part << (6 - index * 3);
    if (!*text) break;
    text += 1;
  }
  return mode;
}
status_t permissions_parse_declaration(char **cursor, struct permissions_declaration *declaration,
    uint8_t exception) {
  struct permissions_declaration nested = {0};
  char *key;
  char *permissions;
  char *file_permissions;
  char *directory_permissions;
  uint32_t property;
  uint32_t mode;
  uint8_t value;
  status_t status;
  permissions = 0;
  file_permissions = 0;
  directory_permissions = 0;
  status = permissions_expect(cursor, '{');
  if (status) return status;
  permissions_skip_space(*cursor);
  if (**cursor != '}') while (1) {
    status = permissions_string(cursor, &key);
    if (status) return status;
    status = permissions_expect(cursor, ':');
    if (status) return status;
    if (!strcmp(key, "owner") || !strcmp(key, "group")) {
      property = !strcmp(key, "owner") ? permissions_owner_mask : permissions_group_mask;
      if (exception) {
        status = permissions_boolean(cursor, &value);
        if (status) return status;
        if (value) declaration->properties |= property;
        else declaration->properties &= ~property;
      } else {
        status = permissions_string(cursor, property == permissions_owner_mask ?
          &declaration->owner : &declaration->group);
        if (status) return status;
        declaration->properties |= property;
      }
    } else if (!strcmp(key, "permissions")) status = permissions_string(cursor, &permissions);
    else if (!strcmp(key, "file_permissions")) status = permissions_string(cursor, &file_permissions);
    else if (!strcmp(key, "directory_permissions")) status = permissions_string(cursor, &directory_permissions);
    else if (!exception && !strcmp(key, "recursive")) status = permissions_boolean(cursor, &declaration->recursive);
    else if (!exception && !strcmp(key, "exception")) {
      permissions_skip_space(*cursor);
      if (**cursor == '{') {
        status = permissions_parse_declaration(cursor, &nested, 1);
        if (status) return status;
        declaration->exception = nested.properties;
      } else {
        status = permissions_boolean(cursor, &value);
        if (status) return status;
        declaration->exception = value ? permissions_all_mask : 0;
      }
    } else return permissions_status_input;
    if (status) return status;
    permissions_skip_space(*cursor);
    if (**cursor != ',') break;
    *cursor += 1;
  }
  status = permissions_expect(cursor, '}');
  if (status) return status;
  if (!file_permissions) file_permissions = permissions;
  if (!directory_permissions) directory_permissions = permissions;
  if (file_permissions) {
    mode = permissions_mode(file_permissions, 0);
    declaration->properties |= exception ? mode : permissions_file_mask;
    declaration->modes |= mode;
  }
  if (directory_permissions) {
    mode = permissions_mode(directory_permissions, !exception) << permissions_directory_shift;
    declaration->properties |= exception ? mode : permissions_directory_mask;
    declaration->modes |= mode;
  }
  return permissions_status_success;
}
status_t permissions_parse_selectors(char **cursor, struct permissions_selector **result) {
  struct permissions_selector *selector;
  uint8_t array;
  status_t status;
  permissions_skip_space(*cursor);
  array = **cursor == '[';
  if (array) {
    *cursor += 1;
    permissions_skip_space(*cursor);
    if (**cursor == ']') {
      *cursor += 1;
      return permissions_status_success;
    }
  }
  while (1) {
    selector = calloc(1, sizeof(*selector));
    if (!selector) return permissions_status_memory;
    *result = selector;
    status = permissions_string(cursor, &selector->text);
    if (status) return status;
    result = &selector->next;
    if (!array) break;
    permissions_skip_space(*cursor);
    if (**cursor != ',') return permissions_expect(cursor, ']');
    *cursor += 1;
  }
  return permissions_status_success;
}
status_t permissions_parse_rule(char **cursor, struct permissions_rule **result) {
  struct permissions_rule *rule;
  struct permissions_rule **child;
  status_t status;
  status = permissions_expect(cursor, '[');
  if (status) return status;
  rule = calloc(1, sizeof(*rule));
  if (!rule) return permissions_status_memory;
  *result = rule;
  status = permissions_parse_selectors(cursor, &rule->selectors);
  if (status) return status;
  child = &rule->children;
  permissions_skip_space(*cursor);
  while (**cursor == ',') {
    *cursor += 1;
    permissions_skip_space(*cursor);
    if (**cursor == '{') status = permissions_parse_declaration(cursor, &rule->declaration, 0);
    else {
      status = permissions_parse_rule(cursor, child);
      if (status) return status;
      child = &(*child)->next;
    }
    if (status) return status;
    permissions_skip_space(*cursor);
  }
  return permissions_expect(cursor, ']');
}
status_t permissions_parse(char **cursor, struct permissions_rule **result) {
  status_t status;
  permissions_skip_space(*cursor);
  while (**cursor) {
    status = permissions_expect(cursor, '[');
    if (status) return status;
    permissions_skip_space(*cursor);
    if (**cursor != ']') while (1) {
      status = permissions_parse_rule(cursor, result);
      if (status) return status;
      result = &(*result)->next;
      permissions_skip_space(*cursor);
      if (**cursor != ',') break;
      *cursor += 1;
    }
    status = permissions_expect(cursor, ']');
    if (status) return status;
    permissions_skip_space(*cursor);
  }
  return permissions_status_success;
}
void permissions_free_rules(struct permissions_rule *rule) {
  struct permissions_rule *next;
  struct permissions_selector *selector;
  struct permissions_selector *next_selector;
  while (rule) {
    next = rule->next;
    permissions_free_rules(rule->children);
    selector = rule->selectors;
    while (selector) {
      next_selector = selector->next;
      free(selector);
      selector = next_selector;
    }
    free(rule);
    rule = next;
  }
}

// Paths and exception scopes
status_t permissions_join(char *parent, char *selector, char **result) {
  size_t parent_length;
  size_t selector_length;
  char *text;
  parent_length = *selector == '/' ? 0 : strlen(parent);
  selector_length = strlen(selector);
  text = malloc(parent_length + selector_length + 2);
  if (!text) return permissions_status_memory;
  memcpy(text, parent, parent_length);
  if (parent_length && *(text + parent_length - 1) != '/') {
    *(text + parent_length) = '/';
    parent_length += 1;
  }
  memcpy(text + parent_length, selector, selector_length + 1);
  *result = text;
  return permissions_status_success;
}
status_t permissions_split(char *text, struct permissions_path *path) {
  char *storage;
  char **components;
  char *component;
  char *state;
  size_t capacity;
  size_t count;
  capacity = 1;
  for (component = text; *component; component += 1) if (*component == '/') capacity += 1;
  storage = strdup(text);
  if (!storage) return permissions_status_memory;
  components = malloc(capacity * sizeof(*components));
  if (!components) {
    free(storage);
    return permissions_status_memory;
  }
  count = 0;
  for (component = strtok_r(storage, "/", &state); component; component = strtok_r(0, "/", &state)) {
    if (!strcmp(component, ".")) continue;
    *(components + count) = component;
    count += 1;
  }
  path->storage = storage;
  path->components = components;
  path->capacity = capacity;
  path->count = count;
  return permissions_status_success;
}
void permissions_free_path(struct permissions_path *path) {
  free(path->storage);
  free(path->components);
}
uint8_t permissions_matches(struct permissions_path *pattern, struct permissions_path *path,
    uint8_t recursive) {
  size_t component;
  size_t position;
  size_t star;
  size_t resume;
  component = 0;
  position = 0;
  star = SIZE_MAX;
  resume = 0;
  while (position < path->count) {
    if (recursive && component == pattern->count) return 1;
    if (component < pattern->count && !strcmp(*(pattern->components + component), "**")) {
      star = component;
      component += 1;
      resume = position;
    } else if (component < pattern->count &&
        !fnmatch(*(pattern->components + component), *(path->components + position), FNM_PERIOD)) {
      component += 1;
      position += 1;
    } else if (star != SIZE_MAX) {
      resume += 1;
      position = resume;
      component = star + 1;
    } else return 0;
  }
  while (component < pattern->count && !strcmp(*(pattern->components + component), "**")) component += 1;
  return component == pattern->count;
}
status_t permissions_collect_exceptions(struct permissions_rule *rule, char *parent,
    struct permissions_exception **result) {
  struct permissions_selector *selector;
  struct permissions_exception *exception;
  char *text;
  status_t status;
  for (; rule; rule = rule->next) {
    for (selector = rule->selectors; selector; selector = selector->next) {
      status = permissions_join(parent, selector->text, &text);
      if (status) return status;
      if (rule->declaration.exception) {
        exception = malloc(sizeof(*exception));
        if (!exception) {
          free(text);
          return permissions_status_memory;
        }
        status = permissions_split(text, &exception->pattern);
        if (status) {
          free(exception);
          free(text);
          return status;
        }
        exception->mask = rule->declaration.exception;
        exception->recursive = rule->declaration.recursive;
        exception->next = *result;
        *result = exception;
      }
      status = permissions_collect_exceptions(rule->children, text, result);
      free(text);
      if (status) return status;
    }
  }
  return permissions_status_success;
}
void permissions_free_exceptions(struct permissions_exception *exception) {
  struct permissions_exception *next;
  while (exception) {
    next = exception->next;
    permissions_free_path(&exception->pattern);
    free(exception);
    exception = next;
  }
}

// Filesystem operations
status_t permissions_path_error(char *operation, struct permissions_path *path) {
  size_t index;
  int error;
  error = errno;
  fprintf(stderr, "permissions: %s: /", operation);
  for (index = 0; index < path->count; index += 1)
    fprintf(stderr, "%s%s", index ? "/" : "", *(path->components + index));
  fprintf(stderr, ": %s\n", strerror(error));
  return permissions_status_system;
}
void permissions_print_quoted_contents(char *text) {
  for (; *text; text += 1) {
    if (*text == '\'') fputs("'\\''", stdout);
    else fputc(*text, stdout);
  }
}
void permissions_print_path(struct permissions_path *path) {
  size_t index;
  fputs(" '/", stdout);
  for (index = 0; index < path->count; index += 1) {
    if (index) fputc('/', stdout);
    permissions_print_quoted_contents(*(path->components + index));
  }
  fputs("'\n", stdout);
}
status_t permissions_apply(struct permissions_declaration *declaration, uint32_t preserve,
    struct permissions_path *path, struct stat *attributes, int parent, char *name, int descriptor,
    uint8_t dry_run) {
  struct passwd *user;
  struct group *group;
  uid_t owner_id;
  gid_t group_id;
  uint32_t properties;
  uint32_t shift;
  mode_t preserved_mode;
  mode_t mode;
  int result;
  properties = declaration->properties & ~preserve;
  owner_id = -1;
  group_id = -1;
  if (properties & permissions_owner_mask) {
    if (!(declaration->resolved & permissions_owner_mask)) {
      errno = 0;
      user = getpwnam(declaration->owner);
      if (!user) {
        if (!errno) errno = ENOENT;
        return permissions_path_error(declaration->owner, path);
      }
      declaration->owner_id = user->pw_uid;
      declaration->resolved |= permissions_owner_mask;
    }
    if (attributes->st_uid != declaration->owner_id) owner_id = declaration->owner_id;
  }
  if (properties & permissions_group_mask) {
    if (!(declaration->resolved & permissions_group_mask)) {
      errno = 0;
      group = getgrnam(declaration->group);
      if (!group) {
        if (!errno) errno = ENOENT;
        return permissions_path_error(declaration->group, path);
      }
      declaration->group_id = group->gr_gid;
      declaration->resolved |= permissions_group_mask;
    }
    if (attributes->st_gid != declaration->group_id) group_id = declaration->group_id;
  }
  if (owner_id != (uid_t)-1 || group_id != (gid_t)-1) {
    if (dry_run) {
      fputs("chown '", stdout);
      if (owner_id != (uid_t)-1) permissions_print_quoted_contents(declaration->owner);
      if (group_id != (gid_t)-1) {
        fputc(':', stdout);
        permissions_print_quoted_contents(declaration->group);
      }
      fputc('\'', stdout);
      permissions_print_path(path);
    } else {
      if (descriptor >= 0) result = fchown(descriptor, owner_id, group_id);
      else result = fchownat(parent, name, owner_id, group_id, AT_SYMLINK_NOFOLLOW);
      if (result) return permissions_path_error("chown", path);
    }
  }
  shift = S_ISDIR(attributes->st_mode) ? permissions_directory_shift : 0;
  if ((properties >> shift) & permissions_file_mask) {
    preserved_mode = (preserve >> shift) & permissions_file_mask;
    mode = ((declaration->modes >> shift) & permissions_file_mask & ~preserved_mode) |
      (attributes->st_mode & preserved_mode);
    if ((attributes->st_mode & 07777) != mode) {
      if (dry_run) {
        printf("chmod %03o", (unsigned int)mode);
        permissions_print_path(path);
      } else {
        if (descriptor >= 0) result = fchmod(descriptor, mode);
        else result = fchmodat(parent, name, mode, 0);
        if (result) return permissions_path_error("chmod", path);
      }
    }
  }
  return permissions_status_success;
}
status_t permissions_visit(struct permissions_execution *execution, struct permissions_path *path,
    int parent, char *name, dev_t device, uint8_t root, uint8_t selected, uint32_t inherited) {
  struct stat attributes;
  struct permissions_exception *exception;
  DIR *directory;
  struct dirent *entry;
  char **components;
  uint32_t preserve;
  int descriptor;
  status_t status;
  preserve = inherited;
  for (exception = execution->exceptions; exception; exception = exception->next) {
    if (!(exception->mask & execution->declaration->properties & ~inherited)) continue;
    if (permissions_matches(&exception->pattern, path, exception->recursive)) {
      preserve |= exception->mask;
      if (exception->recursive) inherited |= exception->mask;
    }
  }
  if (!(execution->declaration->properties & ~inherited)) return permissions_status_success;
  if (fstatat(parent, name, &attributes, AT_SYMLINK_NOFOLLOW)) {
    if (root && errno == ENOENT) return permissions_status_success;
    return permissions_path_error("stat", path);
  }
  if (S_ISLNK(attributes.st_mode)) return permissions_status_success;
  if (root) device = attributes.st_dev;
  if (!selected) selected = permissions_matches(execution->selection, path, 0);
  descriptor = -1;
  directory = 0;
  status = permissions_status_success;
  if (execution->traverse && S_ISDIR(attributes.st_mode) && attributes.st_dev == device) {
    descriptor = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (descriptor < 0) return permissions_path_error("open directory", path);
    directory = fdopendir(descriptor);
    if (!directory) {
      status = permissions_path_error("fdopendir", path);
      close(descriptor);
      return status;
    }
    while (1) {
      errno = 0;
      entry = readdir(directory);
      if (!entry) {
        if (errno) status = permissions_path_error("readdir", path);
        break;
      }
      if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
      if (path->count == path->capacity) {
        components = realloc(path->components, path->capacity * 2 * sizeof(*components));
        if (!components) {
          status = permissions_status_memory;
          break;
        }
        path->components = components;
        path->capacity *= 2;
      }
      *(path->components + path->count) = entry->d_name;
      path->count += 1;
      status = permissions_visit(execution, path, descriptor, entry->d_name, device, 0,
        selected && execution->declaration->recursive, inherited);
      path->count -= 1;
      if (status) break;
    }
  }
  if (!status && selected) status = permissions_apply(execution->declaration, preserve, path,
    &attributes, parent, name, descriptor, execution->dry_run);
  if (directory && closedir(directory) && !status) status = permissions_path_error("closedir", path);
  return status;
}

// Rule execution
status_t permissions_execute_declaration(struct permissions_rule *rule, char *text, uint8_t no_exceptions,
    uint8_t dry_run) {
  struct permissions_execution execution = {0};
  struct permissions_path selection;
  struct permissions_path path;
  glob_t roots = {0};
  char *star;
  char *end;
  char *name;
  char saved;
  size_t index;
  size_t length;
  int result;
  status_t status;
  execution.declaration = &rule->declaration;
  execution.traverse = rule->declaration.recursive;
  execution.dry_run = dry_run;
  star = text;
  while ((star = strstr(star, "/**")) && *(star + 3) && *(star + 3) != '/') star += 3;
  if (star) {
    status = permissions_split(text, &selection);
    if (status) return status;
    execution.selection = &selection;
    execution.traverse = 1;
  }
  status = permissions_status_success;
  if (!no_exceptions) status = permissions_collect_exceptions(rule->children, text, &execution.exceptions);
  if (!status) {
    if (star) {
      end = star == text ? star + 1 : star;
      saved = *end;
      *end = 0;
      result = glob(text, 0, 0, &roots);
      *end = saved;
    } else result = glob(text, 0, 0, &roots);
    if (!result) {
      for (index = 0; index < roots.gl_pathc; index += 1) {
        name = *(roots.gl_pathv + index);
        length = strlen(name);
        while (length > 1 && *(name + length - 1) == '/') length -= 1;
        *(name + length) = 0;
        status = permissions_split(name, &path);
        if (status) break;
        status = permissions_visit(&execution, &path, AT_FDCWD, name, 0, 1, !star, 0);
        permissions_free_path(&path);
        if (status) break;
      }
    } else if (result == GLOB_NOSPACE) status = permissions_status_memory;
    else if (result != GLOB_NOMATCH) {
      fprintf(stderr, "permissions: glob: %s\n", text);
      status = permissions_status_system;
    }
    globfree(&roots);
  }
  permissions_free_exceptions(execution.exceptions);
  if (execution.selection) permissions_free_path(&selection);
  return status;
}
status_t permissions_execute_rule(struct permissions_rule *rule, char *parent, uint8_t no_exceptions,
    uint8_t dry_run) {
  struct permissions_selector *selector;
  struct permissions_rule *child;
  char *text;
  status_t status;
  if (rule->declaration.properties) for (selector = rule->selectors; selector; selector = selector->next) {
    status = permissions_join(parent, selector->text, &text);
    if (status) return status;
    status = permissions_execute_declaration(rule, text, no_exceptions, dry_run);
    free(text);
    if (status) return status;
  }
  for (child = rule->children; child; child = child->next) {
    for (selector = rule->selectors; selector; selector = selector->next) {
      status = permissions_join(parent, selector->text, &text);
      if (status) return status;
      status = permissions_execute_rule(child, text, no_exceptions, dry_run);
      free(text);
      if (status) return status;
    }
  }
  return permissions_status_success;
}
status_t permissions_working_directory(char **result) {
  char *directory;
  char *resized;
  char *escaped;
  char *source;
  char *target;
  size_t capacity;
  capacity = 256;
  directory = malloc(capacity);
  if (!directory) return permissions_status_memory;
  while (!getcwd(directory, capacity)) {
    if (errno != ERANGE) {
      perror("permissions: getcwd");
      free(directory);
      return permissions_status_system;
    }
    capacity *= 2;
    resized = realloc(directory, capacity);
    if (!resized) {
      free(directory);
      return permissions_status_memory;
    }
    directory = resized;
  }
  escaped = malloc(strlen(directory) * 2 + 1);
  if (!escaped) {
    free(directory);
    return permissions_status_memory;
  }
  target = escaped;
  for (source = directory; *source; source += 1) {
    if (strchr("\\*?[", *source)) {
      *target = '\\';
      target += 1;
    }
    *target = *source;
    target += 1;
  }
  *target = 0;
  free(directory);
  *result = escaped;
  return permissions_status_success;
}
int main(int argument_count, char **argument_values) {
  struct permissions_rule *rules;
  struct permissions_rule *rule;
  char *input;
  char *cursor;
  char *directory;
  size_t capacity;
  ssize_t length;
  simple_option_parser_declare(options);
  uint32_t option_count;
  uint32_t rest_index;
  uint8_t no_exceptions;
  uint8_t dry_run;
  status_t status;
  rules = 0;
  input = 0;
  capacity = 0;
  simple_option_parser_set_option(options, 'e', 0);
  simple_option_parser_set_option(options, 'd', 0);
  option_count = argument_count - 1;
  if (!simple_option_parser(option_count, argument_values + 1, options, &rest_index) ||
      rest_index != option_count) {
    fputs("usage: permissions [-e] [-d]\n", stderr);
    return permissions_status_input;
  }
  no_exceptions = options['e'].is_present;
  dry_run = options['d'].is_present;
  length = getdelim(&input, &capacity, 0, stdin);
  if (length < 0) {
    if (feof(stdin) && !ferror(stdin)) status = permissions_status_success;
    else {
      perror("permissions: read");
      status = permissions_status_system;
    }
    free(input);
    return status;
  }
  if (ferror(stdin)) {
    perror("permissions: read");
    free(input);
    return permissions_status_system;
  }
  cursor = input;
  if (memchr(input, 0, length)) status = permissions_status_input;
  else status = permissions_parse(&cursor, &rules);
  if (status == permissions_status_input)
    fprintf(stderr, "permissions: invalid sheet at byte %zu\n", (size_t)(cursor - input));
  if (!status && rules) {
    status = permissions_working_directory(&directory);
    if (!status) {
      for (rule = rules; rule; rule = rule->next) {
        status = permissions_execute_rule(rule, directory, no_exceptions, dry_run);
        if (status) break;
      }
      free(directory);
    }
  }
  if (dry_run && (fflush(stdout) || ferror(stdout)) && !status) {
    fputs("permissions: write failed\n", stderr);
    status = permissions_status_system;
  }
  if (status == permissions_status_memory) fputs("permissions: out of memory\n", stderr);
  permissions_free_rules(rules);
  free(input);
  return status;
}
