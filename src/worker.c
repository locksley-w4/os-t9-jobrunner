/* Worker and limits (Botir): connect and announce capacity, receive and run
 * jobs through fork/exec, capture output, enforce timeout/cancel on the whole
 * process group, report final status/output, reap children, and clean up on
 * SIGTERM. A worker may be restarted by hand after a server restart.
 */
