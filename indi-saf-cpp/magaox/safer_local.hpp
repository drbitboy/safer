/** \file safer_local.hpp
  * \brief MagAO-X app wrapping the safer store-and-forward bridge's local
  *        side (saf_local), modeled on apps/xindiserver/xindiserver.hpp.
  *
  * safer_local is a MagAOXApp<false>: it is NOT an INDI driver. It stays an
  * INDI *client* of the local indiserver (TCP), exactly like the standalone
  * saf_local program. The safer code is linked in as libsafer (see
  * ../Makefile target `libsafer`); this file only adapts configuration,
  * logging and the app life cycle to the MagAO-X framework:
  *
  *   setupConfig()/loadConfig()  config file + command line -> member values
  *   appStartup()                validate, init_safer_local()
  *   appLogic()                  one saf::safer_pass() per call
  *   appShutdown()               saf::safer_shutdown(), stop the log thread
  *
  * saf_log writes its lines to stderr. As xindiserver does for indiserver,
  * init_safer_local() routes stderr into a pipe and a log thread turns each
  * line into a MagAO-X log entry (processSaferLog()).
  *
  * UNVERIFIED: written against xindiserver.hpp/MagAOXApp.hpp
  * (btcarcich/resurrector-with-minMaths @ 27bf45b) but NOT compiled against
  * libMagAOX; see ../magaox/README.md.
  */

#ifndef safer_local_hpp
#define safer_local_hpp

#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sched.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "../../libMagAOX/libMagAOX.hpp" //Note this is included on command line to trigger pch
#include "../../magaox_git_version.h"

// From the safer repo (indi-saf-cpp/include), add -I for it in the Makefile.
#include "saf_local.hpp"
#include "saf_local_config.hpp"

namespace MagAOX
{
namespace app
{

/** The safer_local application class.
  *
  * Config file keys (all optional; defaults in parentheses), put at the top
  * level of <name>.conf (or on the command line as --key=value):
  *   inboundDir (<sysPath>inbound), outboundDir (<sysPath>outbound),
  *   outboundLinkDir, inboundLinkDir (each <dir>/link), Port (7624),
  *   Host (127.0.0.1), mailboxLimit (100), reconnectDelayMs (1000),
  *   v (verbosity: -v, -vv on the command line, or v=1[,2] under [safer] in the file).
  * The app name (-n/--name, which also selects <name>.conf) is the safer
  * instance name and the INDI device name that carries the dump_time and
  * dump_count control vectors. The pause between laps is the framework's
  * loopPause (-p, nanoseconds).
  *
  * \ingroup apps
  */
class safer_local : public MagAOXApp<false>
{

protected:

   std::string m_inboundDir;        ///< Inbound mailbox directory
   std::string m_outboundDir;       ///< Outbound mailbox directory
   std::string m_outboundLinkDir;   ///< Outbound archive (link) directory; empty -> <outboundDir>/link
   std::string m_inboundLinkDir;    ///< Inbound archive (link) directory; empty -> <inboundDir>/link
   int m_saferPort {7624};          ///< The local indiserver's port
   std::string m_saferHost {"127.0.0.1"}; ///< The local indiserver's host
   int m_mailboxLimit {100};        ///< Max mailbox records handled per lap
   int m_reconnectDelayMs {1000};   ///< Wait after a failed connect, ms
   int m_saferVerbose {0};          ///< safer log verbosity, 0, 1 (-v) or 2 (-vv)

   saf::Config m_saferConfig;       ///< The safer Config built by init_safer_local()

   int m_saferOrigStderr {-1};      ///< The original stderr, restored on shutdown
   int m_saferStderr {-1};          ///< The read end of the pipe that stderr is routed to
   int m_saferStderr_input {-1};    ///< The write end, also used to wake up the log thread on shutdown.

   int m_saferLogThreadPrio {0};    ///< Priority of the log capture thread, should normally be 0.

   std::atomic<bool> m_saferLogStop {false}; ///< Tells the log thread to exit (set by appShutdown)

   std::thread m_saferLogThread;    ///< A separate thread for capturing safer logs

   bool m_saferStarted {false};     ///< True once safer_setup() succeeded; guards appShutdown()

public:
   /// Default c'tor.
   safer_local();

   /// D'tor, declared and defined for noexcept.  Makes sure the log thread is not left running.
   ~safer_local() noexcept
   {
      saferLogThreadStop();
   }

   virtual void setupConfig();

   virtual void loadConfig();

   /// Builds the saf::Config from the config values, routes stderr into a pipe, starts the log thread, and sets up safer.
   /** The log thread is started BEFORE safer_setup(), so anything it logs
     * cannot fill the pipe and block.
     *
     * \returns 0 on success.
     * \returns -1 on error (fatal).
     */
   int init_safer_local();

   ///Thread starter, called by saferLogThreadStart on thread construction.  Calls saferLogThreadExec.
   static void _saferLogThreadStart( safer_local * l /**< [in] a pointer to a safer_local instance (normally this) */);

   /// Start the log capture.
   int saferLogThreadStart();

   /// Execute the log capture.
   void saferLogThreadExec();

   /// Tell the log thread to exit, wake it, and join it (safe to call twice).
   void saferLogThreadStop();

   /// Process a log line from safer, putting it into MagAO-X standard form
   int processSaferLog( std::string logs );

   /// Startup functions
   /**
     * Validates the configuration and starts safer.
     */
   virtual int appStartup();

   /// Implementation of the FSM for safer_local.
   virtual int appLogic();

   /// Shuts safer down, and stops the log capture thread.
   virtual int appShutdown();

};

inline
safer_local::safer_local() : MagAOXApp(MAGAOX_CURRENT_SHA1, MAGAOX_REPO_MODIFIED)
{
   // NOTE: do NOT set m_configBase. It names a *shared base* config file
   // (xindiserver uses "sshTunnels"); setting it makes the framework look
   // for /opt/MagAOX/config/<m_configBase>.conf in addition to the
   // per-instance <name>.conf (e.g. safer_ground.conf).

   //Default 0.1s: saf::safer_pass() waits up to 100 ms in select()
   m_loopPause = 100000000;

   return;
}

inline
void safer_local::setupConfig()
{
   // Short options: only P and v. n (name) and p (loopPause) belong to the framework.
   config.add("inboundDir", "", "inboundDir", argType::Required, "", "inboundDir", false, "string", "Inbound mailbox directory, default <sysPath>inbound");
   config.add("outboundDir", "", "outboundDir", argType::Required, "", "outboundDir", false, "string", "Outbound mailbox directory, default <sysPath>outbound");
   config.add("outboundLinkDir", "", "outboundLinkDir", argType::Required, "", "outboundLinkDir", false, "string", "Directory for the outbound archive sending.zip, default <outboundDir>/link");
   config.add("inboundLinkDir", "", "inboundLinkDir", argType::Required, "", "inboundLinkDir", false, "string", "Directory where the inbound archive sending.zip arrives, default <inboundDir>/link");

   config.add("Port", "P", "Port", argType::Required, "", "Port", false, "int", "The local indiserver's port, default 7624");
   config.add("Host", "", "Host", argType::Required, "", "Host", false, "string", "The local indiserver's host, default 127.0.0.1");

   config.add("mailboxLimit", "", "mailboxLimit", argType::Required, "", "mailboxLimit", false, "int", "Max mailbox records handled per lap, default 100");
   config.add("reconnectDelayMs", "", "reconnectDelayMs", argType::Required, "", "reconnectDelayMs", false, "int", "Wait after a failed indiserver connect, in ms, default 1000");

   config.add("safer.v", "v", "", argType::True, "safer", "v", false, "int", "safer log verbosity: -v or -vv");
}

inline
void safer_local::loadConfig()
{
   //Directories default under the app's system directory (sysPath ends in '/').
   m_inboundDir = sysPath + "inbound";
   m_outboundDir = sysPath + "outbound";

   config(m_inboundDir, "inboundDir");
   config(m_outboundDir, "outboundDir");
   config(m_outboundLinkDir, "outboundLinkDir");
   config(m_inboundLinkDir, "inboundLinkDir");

   config(m_saferPort, "Port");
   config(m_saferHost, "Host");

   config(m_mailboxLimit, "mailboxLimit");
   config(m_reconnectDelayMs, "reconnectDelayMs");

   //From command-line:
   m_saferVerbose = config.verbosity("safer.v");

   if (!m_saferVerbose) {
      //If there were no -v options on the command line, then
      //check if v=1[,2] was in the config file
      std::vector<std::string> vs;
      config(vs, "safer.v");
      m_saferVerbose = vs.size();
   }
   if (m_saferVerbose > 2) m_saferVerbose = 2;
}

inline
int safer_local::init_safer_local()
{
   // Build the safer Config from the framework's config values
   saf::Config & c = m_saferConfig;
   c.name = m_configName;
   c.inboundDir = m_inboundDir;
   c.outboundDir = m_outboundDir;
   c.outboundLinkDir = m_outboundLinkDir;
   c.inboundLinkDir = m_inboundLinkDir;
   c.indiserverPort = static_cast<uint16_t>(m_saferPort);
   c.indiserverHost = m_saferHost;
   c.mailboxLimit = m_mailboxLimit;
   c.reconnectDelayMs = m_reconnectDelayMs;
   c.verbose = m_saferVerbose;
   c.loopPauseNs = 0; // the framework paces appLogic() with m_loopPause

   std::string errOut;
   if(!saf::validateConfig(c, errOut))
   {
      log<software_critical>({__FILE__, __LINE__, "Invalid safer configuration: " + errOut});
      return -1;
   }

   // Create pipe pair to route the fprintf(stderr,...) of saf_log to
   // logging via the intermediate logging thread saferLogThreadExec
   int filedes[2];
   if (pipe(filedes) == -1)
   {
      log<software_error>({__FILE__, __LINE__, errno});
      return -1;
   }

   // Keep the original stderr so appShutdown() can restore it
   m_saferOrigStderr = dup(STDERR_FILENO);

   // Route (int)STDERR_FILENO, and also (FILE*)stderr, to pipe input.
   // I.e. data written to filedes[1] can be read from filedes[0]
   while ((dup2(filedes[1], STDERR_FILENO) == -1) && (errno == EINTR)) {}

   // Save pipe for logging thread; see saferLogThreadExec()
   m_saferStderr = filedes[0];
   m_saferStderr_input = filedes[1];

   // Start logging thread to read filedes[0] ***BEFORE*** safer_setup(),
   // so logging during setup cannot fill the I/O buffer and block
   if(saferLogThreadStart() < 0)
   {
      log<software_critical>({__FILE__, __LINE__});
      return -1;
   }

   // Here's the beef:  set up safer (no signal handlers; the framework owns those)
   if(saf::safer_setup(c) != 0)
   {
      log<software_critical>({__FILE__, __LINE__, "safer_setup failed"});
      return -1;
   }
   m_saferStarted = true;

   if(m_log.logLevel() <= logPrio::LOG_INFO)
   {
      log<text_log>("safer initialized, name " + c.name + ", indiserver " + c.indiserverHost + ":" + std::to_string(c.indiserverPort));
   }

   return 0;
}

inline
void safer_local::_saferLogThreadStart( safer_local * l)
{
   l->saferLogThreadExec();
}

inline
int safer_local::saferLogThreadStart()
{
   try
   {
      m_saferLogThread  = std::thread( _saferLogThreadStart, this);
   }
   catch( const std::exception & e )
   {
      log<software_error>({__FILE__,__LINE__, std::string("Exception on safer log thread start: ") + e.what()});
      return -1;
   }
   catch( ... )
   {
      log<software_error>({__FILE__,__LINE__, "Unkown exception on safer log thread start"});
      return -1;
   }

   if(!m_saferLogThread.joinable())
   {
      log<software_error>({__FILE__, __LINE__, "safer log thread did not start"});
      return -1;
   }

   sched_param sp;
   sp.sched_priority = m_saferLogThreadPrio;

   int rv = pthread_setschedparam( m_saferLogThread.native_handle(), SCHED_OTHER, &sp);

   if(rv != 0)
   {
      log<software_error>({__FILE__, __LINE__, rv, "Error setting thread params."});
      return -1;
   }

   return 0;

}

inline
void safer_local::saferLogThreadExec()
{
   char buffer[4097];

   std::string logs;

   // Runs until appShutdown() sets m_saferLogStop AND wakes us with a byte
   // (m_shutdown is not used, so the last messages, e.g. "shutting down",
   // are still processed).
   while(!m_saferLogStop)
   {
      ssize_t count = read(m_saferStderr, buffer, sizeof(buffer)-1);
      if (count <= 0)
      {
         continue; // EINTR or spurious wakeup
      }

      // Append, dropping the '\0' wake-up byte
      for(ssize_t i=0; i<count; ++i)
      {
         if(buffer[i] != '\0') logs += buffer[i];
      }

      // Process every complete line; keep a trailing partial line for next time.
      size_t bol = 0;
      while(bol < logs.size())
      {
         size_t eol = logs.find('\n', bol);
         if(eol == std::string::npos) break;

         processSaferLog(logs.substr(bol, eol-bol));
         bol = eol + 1;
      }
      logs.erase(0, bol);
   }

   if(!logs.empty()) processSaferLog(logs); // flush an unterminated last line
}

inline
void safer_local::saferLogThreadStop()
{
   if(!m_saferLogThread.joinable()) return;

   // Tell the log thread to stop, and wake it up by sending it data
   m_saferLogStop = true;

   if(m_saferStderr_input >= 0)
   {
      char w = '\0';
      ssize_t nwr = write(m_saferStderr_input, &w, 1);
      if(nwr != 1)
      {
         log<software_error>({__FILE__, __LINE__, errno });
         log<software_error>({__FILE__, __LINE__, "Error on write to safer log thread. Sending SIGTERM."});
         pthread_kill(m_saferLogThread.native_handle(), SIGTERM);
      }
   }

   m_saferLogThread.join();
}

inline
int safer_local::processSaferLog( std::string logs )
{
   // saf_log lines look like "<name>: <message>"; errors like
   // "<name>: ERROR: <message>".
   std::string prefix = m_configName + ": ";
   std::string logstr = logs;
   if(logstr.compare(0, prefix.size(), prefix) == 0) logstr.erase(0, prefix.size());

   if(logstr.empty()) return 0;

   logPrioT prio = logPrio::LOG_INFO;

   if(logstr.compare(0, 7, "ERROR: ") == 0)
   {
      prio = logPrio::LOG_ERROR;
      logstr.erase(0, 7);
   }

   log<text_log>("safer: " + logstr, prio);

   return 0;
}

inline
int safer_local::appStartup()
{
   if(init_safer_local() < 0)
   {
      log<software_critical>({__FILE__, __LINE__});
      return -1;
   }

   return 0;
}

inline
int safer_local::appLogic()
{
   saf::safer_pass(m_saferConfig);

   if(saf::safer_connected()) state(stateCodes::CONNECTED);
   else state(stateCodes::NOTCONNECTED);

   return 0;
}

inline
int safer_local::appShutdown()
{
   // Close the connection and free the parser; its "shutting down" message
   // goes through the pipe, so the log thread must still be running.
   if(m_saferStarted)
   {
      saf::safer_shutdown();
      m_saferStarted = false;
   }

   // Stop the log thread (it flushes what is already in the pipe first)
   saferLogThreadStop();

   // Put stderr back and close the pipe, so late writes cannot fill an unread pipe
   if(m_saferOrigStderr >= 0)
   {
      while ((dup2(m_saferOrigStderr, STDERR_FILENO) == -1) && (errno == EINTR)) {}
      close(m_saferOrigStderr);
      m_saferOrigStderr = -1;
   }
   if(m_saferStderr >= 0) { close(m_saferStderr); m_saferStderr = -1; }
   if(m_saferStderr_input >= 0) { close(m_saferStderr_input); m_saferStderr_input = -1; }

   return 0;
}

} //namespace app
} //namespace MagAOX

#endif //safer_local_hpp
