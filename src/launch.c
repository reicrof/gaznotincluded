#include "grenville.h"
#include <errno.h>
#include <limits.h>

Launch launch_defaults(void)
{
   return (Launch){.port = 42000, .clients = 1, .threaded = true};
}

void launch_help(void)
{
   puts("Grenville\n"
        "Usage: grenville [mode] [options]\n"
        "Run without arguments to open the main menu.\n"
        "\n"
        "Play\n"
        "  --name TEXT           Player name (1 to 32 Unicode code points)\n"
        "  --solo                Start a single-player game\n"
        "  --host                Host a multiplayer room and play\n"
        "  --dedicated           Host a server without a window or local player\n"
        "  --editor              With --dedicated, let the first player control shared F12\n"
        "                        Control passes to the longest-connected player on leave\n"
        "  --join CODE           Join a room by code\n"
        "  --connect HOST        Connect directly to a server by hostname or IP\n"
        "\n"
        "Networking\n"
        "  --port PORT           Direct connection port (default 42000)\n"
        "  --cert FILE --key FILE  Server certificate and private key for direct play\n"
        "  --ca FILE             Certificate authority to trust when connecting\n"
        "  --loopback            Accept direct connections only from this machine\n"
        "  --relay               Use the relay with --join CODE\n"
        "  --net-stats           Print network statistics\n"
        "\n"
        "Replay and diagnostics\n"
        "  --rewind              Enable rewind for solo play\n"
        "  --review FILE|latest  Watch a match recording\n"
        "  --host-replay FILE    Replay a private host recording\n"
        "  --headless            Run without a window\n"
        "  --threaded            Use worker physics (default)\n"
        "  --single-threaded     Diagnose physics issues (unavailable in shared F12)\n"
        "  -h, --help            Print this help and exit");
}

static bool valid_mode(const Launch *o, bool legacyMatchFlag)
{
   bool joining = o->connect || o->code;
   bool online = o->host || joining;
   bool viewer = o->hostViewer || o->review;
   bool scripted = o->test || o->playtest || o->autoPlay;

   if (viewer && (online || o->solo || o->characters || o->style || scripted || o->record ||
                  (o->hostViewer && o->review) || (o->playback && o->recover)))
      return false;
   if (o->rewind && (online || viewer || scripted || o->style || o->characters))
      return false;
   if (o->record && (joining || o->characters || o->style || scripted))
      return false;
   if (o->characters && (o->headless || o->style || o->solo || online))
      return false;
   if (o->playtest && (o->test || o->autoPlay || o->style || o->frames || o->solo || o->code ||
                       (o->host && !o->cert)))
      return false;
   if (o->autoPlay && (!o->headless || (!o->cert && !o->connect && !o->directoryPort)))
      return false;
   if (o->directoryPort && (!o->roots || (!o->host && !o->code) || o->connect || o->cert))
      return false;
   if ((o->loopback && (!o->host || !o->cert)) || (legacyMatchFlag && !o->host) || (o->relay && !o->code))
      return false;
   return !(online && (o->test || o->style || o->solo)) && !(o->host && joining) && !(o->connect && o->code);
}

static bool number(const char *name, const char *arg, int min, int max, int *value)
{
   char *end;
   errno = 0;
   long n = strtol(arg, &end, 10);
   if (errno || end == arg || *end || n < min || n > max)
   {
      fprintf(stderr, "Invalid value for %s: %s (expected %d to %d)\n", name, arg, min, max);
      return false;
   }
   *value = (int)n;
   return true;
}

bool parse_launch(Launch *out, int argc, char **argv)
{
   Launch o = launch_defaults();
   bool legacyMatchFlag = false, dedicatedRequested = false;
   for (int j = 1; j < argc; j++)
   {
      const char *a = argv[j];
      if (!strcmp(a, "--host-replay") && j + 1 < argc)
      {
         o.hostViewer = true;
         o.playback = argv[++j];
      }
      else if (!strcmp(a, "--name") && j + 1 < argc)
         o.rawName = argv[++j];
      else if (!strcmp(a, "--host-crash"))
         o.hostViewer = o.recover = true;
      else if (!strcmp(a, "--review") && j + 1 < argc)
         o.review = argv[++j];
      else if (!strcmp(a, "--history-base") && j + 1 < argc)
         o.base = argv[++j];
      else if (!strcmp(a, "--loopback"))
         o.loopback = true;
      else if (!strcmp(a, "--no-history"))
         o.noHistory = true;
      else if (!strcmp(a, "--record"))
         o.record = true;
      else if (!strcmp(a, "--rewind"))
         o.rewind = true;
      else if (!strcmp(a, "--share-matches") || !strcmp(a, "--record-matches"))
         legacyMatchFlag = true;  // Older host launch commands remain valid.
      else if (!strcmp(a, "--defense"))
         o.test = o.headless = o.defense = true;
      else if (!strcmp(a, "--playtest"))
         o.playtest = o.headless = true;
      else if (!strcmp(a, "--test"))
         o.test = o.headless = true;
      else if (!strcmp(a, "--dedicated"))
         dedicatedRequested = o.host = o.headless = true;
      else if (!strcmp(a, "--editor"))
         o.editor = true;
      else if (!strcmp(a, "--headless"))
         o.headless = true;
      else if (!strcmp(a, "--threaded"))
         o.threaded = true;
      else if (!strcmp(a, "--single-threaded"))
         o.threaded = false;
      else if (!strcmp(a, "--characters"))
         o.characters = true;
      else if (!strcmp(a, "--solo"))
         o.solo = true;
      else if (!strcmp(a, "--host"))
         o.host = true;
      else if (!strcmp(a, "--autoplay"))
         o.autoPlay = true;
      else if (!strcmp(a, "--interaction-test"))
         o.autoPlay = o.coopTest = o.interactions = true;
      else if (!strcmp(a, "--continuity-test"))
         o.autoPlay = o.continuity = true;
      else if (!strcmp(a, "--coop-test"))
         o.autoPlay = o.coopTest = true;
      else if (!strcmp(a, "--net-stats"))
         o.netStats = true;
      else if (!strcmp(a, "--relay"))
         o.relay = true;
      else if (!strcmp(a, "--connect") && j + 1 < argc)
         o.connect = argv[++j];
      else if (!strcmp(a, "--join") && j + 1 < argc)
         o.code = argv[++j];
      else if (!strcmp(a, "--cert") && j + 1 < argc)
         o.cert = argv[++j];
      else if (!strcmp(a, "--key") && j + 1 < argc)
         o.key = argv[++j];
      else if (!strcmp(a, "--ca") && j + 1 < argc)
         o.roots = argv[++j];
      else if (!strcmp(a, "--clients") && j + 1 < argc)
      {
         if (!number(a, argv[++j], 0, INT_MAX, &o.clients))
            return false;
         o.clients = clamp(o.clients, 1, 9);
      }
      else if (!strcmp(a, "--port") && j + 1 < argc)
      {
         if (!number(a, argv[++j], 0, 65535, &o.port))
            return false;
      }
      else if (!strcmp(a, "--local-directory") && j + 1 < argc)
      {
         if (!number(a, argv[++j], 1024, 65535, &o.directoryPort))
            return false;
      }
      else if (!strcmp(a, "--preview") && j + 1 < argc)
      {
         o.frames = 320;
         if (!number(a, argv[++j], 0, INT_MAX, &o.style))
            return false;
      }
      else if (!strcmp(a, "--ticks") && j + 1 < argc)
      {
         if (!number(a, argv[++j], 0, INT_MAX, &o.frames))
            return false;
      }
      else
      {
         fprintf(stderr, "Unknown or incomplete option %s\n", a);
         return false;
      }
   }
   if (o.editor && !dedicatedRequested)
   {
      fprintf(stderr, "--editor requires --dedicated. Clients join normally.\n");
      return false;
   }
   if ((dedicatedRequested && (o.autoPlay || o.playtest)) || !valid_mode(&o, legacyMatchFlag))
   {
      fprintf(stderr, "Select one launch mode. Automated sessions require headless direct or local directory "
                      "connections. --relay requires --join.\n");
      return false;
   }
   bool server = o.host && o.headless && !o.autoPlay && !o.playtest;
   bool required = !server && (o.host || o.connect || o.code);
   if (!server && !o.review && !o.hostViewer && (required || o.rawName))
   {
      const char *text = o.rawName ? o.rawName : "";
      fw_player_name_t checked = fw_player_name_validate(text, strlen(text));
      o.promptName = (required || o.solo) && checked.error && (required || checked.error != FW_NAME_EMPTY);
      if (o.promptName && o.headless)
      {
         fprintf(stderr, "%s Supply --name TEXT (1 to 32 Unicode code points).\n", fw_player_name_error(checked.error));
         return false;
      }
      if (!checked.error)
         fw_name_set(&o.selected, text, strlen(text));
   }
   *out = o;
   return true;
}
