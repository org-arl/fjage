/******************************************************************************

Copyright (c) 2018, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.connectors;

import java.io.*;
import java.net.*;
import java.util.*;
import java.util.concurrent.TimeUnit;
import java.util.logging.Logger;

/**
 * TCP hub server. All incoming connections to the TCP server are aggregated
 * into a single connector. All data in/out of the input/output streams of this
 * connector are common across all TCP clients.
 */
public class TcpHubConnector extends Thread implements Connector {

  private static final boolean MACOS = System.getProperty("os.name", "").toLowerCase().startsWith("mac");

  protected int port;
  protected boolean telnet;
  protected ServerSocket sock = null;
  protected OutputThread outThread = null;
  protected final List<ClientThread> clientThreads = Collections.synchronizedList(new ArrayList<>());
  protected Logger log = Logger.getLogger(getClass().getName());
  protected PseudoInputStream pin = new PseudoInputStream();
  protected PseudoOutputStream pout = new PseudoOutputStream();
  protected ConnectionListener listener = null;

  /**
   * Creates a TCP server running on a specified port.
   *
   * @param port TCP port number (0 to autoselect).
   * @param telnet true to negotiate character mode using telnet protocol,
   *               false to leave the choice to the client.
   * @throws UncheckedIOException if the port cannot be bound (e.g. already in use).
   */
  public TcpHubConnector(int port, boolean telnet) {
    this.telnet = telnet;
    try {
      sock = new ServerSocket();
      // on macOS, address reuse lets a socket on all addresses share a port with a socket
      // listening on one address (e.g. 127.0.0.1), so a port in use would go undetected
      if (MACOS) sock.setReuseAddress(false);
      sock.bind(new InetSocketAddress(port));
    } catch (IOException ex) {
      close();
      throw new UncheckedIOException("Unable to listen on TCP port " + port, ex);
    }
    this.port = sock.getLocalPort();
    try {
      setName("tcp://"+InetAddress.getLocalHost().getHostAddress()+":"+this.port);
    } catch (UnknownHostException ex) {
      setName("tcp://0.0.0.0:"+this.port);
    }
    setDaemon(true);
    start();
  }

  /**
   * Creates a TCP server running on a specified port.
   *
   * @param port TCP port number (0 to autoselect).
   * @throws UncheckedIOException if the port cannot be bound (e.g. already in use).
   */
  public TcpHubConnector(int port) {
    this(port, false);
  }

  /**
   * Get the TCP port on which the server listens for connections.
   */
  public int getPort() {
    return port;
  }

  /**
   * Shutdown the TCP server.
   */
  @Override
  public void close() {
    synchronized(clientThreads) {
      for (ClientThread t: clientThreads)
        t.close();
    }
    clientThreads.clear();
    if (sock == null) return;
    try {
      sock.close();
    } catch (IOException ex) {
      // do nothing
    }
    sock = null;
    pin.close();
    pout.close();
    pin = null;
    pout = null;
  }

  @Override
  public boolean isReliable() {
    return true;
  }

  @Override
  public boolean waitOutputCompletion(long timeout) {
    long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeout);
    while (pout != null && pout.available() > 0) {
      if (System.nanoTime() - deadline > 0) return false;
      try {
        sleep(10);
      } catch (InterruptedException ex) {
        Thread.currentThread().interrupt();
        return false;
      }
    }
    return true;
  }

  @Override
  public void run() {
    outThread = new OutputThread();
    outThread.start();
    log.info("Listening on port "+port);
    ServerSocket s;
    while ((s = sock) != null) {
      try {
        new ClientThread(this, s.accept()).start();
      } catch (IOException ex) {
        // socket closed by close(), or a failed accept
      }
    }
    log.info("Stopped listening");
    outThread.close();
    outThread = null;
  }

  @Override
  public InputStream getInputStream() {
    return pin;
  }

  @Override
  public OutputStream getOutputStream() {
    return pout;
  }

  @Override
  public void setConnectionListener(ConnectionListener listener) {
    this.listener = listener;
  }

  @Override
  public String[] connections() {
    // return all active (check if sock.isClosed) connections in the format "ip:port"
    return clientThreads.stream().map(t -> t.client).filter(s -> s != null && !s.isClosed())
        .map(s -> s.getInetAddress().getHostAddress()+":"+s.getPort())
        .toArray(String[]::new);
  }

  @Override
  public String toString() {
    return getName();
  }

  // thread to monitor incoming data on output stream and write to TCP clients

  private class OutputThread extends Thread {

    OutputThread() {
      setName(getClass().getSimpleName());
      setDaemon(true);
    }

    @Override
    public void run() {
      while (pout != null && pout.available() >= 0) {
        int c = pout.read();
        if (c >= 0) {
          synchronized(clientThreads) {
            for (ClientThread t: clientThreads)
              t.write(c);
          }
        }
      }
    }

    void close() {
      if (pout != null) pout.close();
    }

  }

  // threads to monitor incoming data from TCP clients and write to input stream

  private class ClientThread extends Thread {

    Socket client;
    OutputStream out = null;
    TcpHubConnector conn;
    boolean negotiated = false;

    ClientThread(TcpHubConnector conn, Socket client) {
      setName(getClass().getSimpleName());
      setDaemon(true);
      this.conn = conn;
      this.client = client;
    }

    @Override
    public void run() {
      clientThreads.add(this);
      String cname = "(unknown)";
      InputStream in = null;
      try {
        cname = client.getInetAddress().toString();
        log.info("New connection from "+cname);
        in = client.getInputStream();
        out = client.getOutputStream();
        // initial negotiation
        if (telnet) {
          int[] negotiationBytes = new int[] {
            255, 251, 1,
            255, 251, 3,
            255, 252, 34,
            27, 91, 63, 50, 48, 48, 52, 104
          };
          for (int b: negotiationBytes)
            out.write(b);
          out.flush();
        }
        if (listener != null) listener.connected(conn);
        negotiated = true;
        boolean iac = false;
        int skip = 0;
        while (!Thread.interrupted()) {
          int c = in.read();
          if (skip > 0) skip--;
          else if (iac) {
            iac = false;
            if (c == 255) pin.write(c);
            else if (c >= 251) skip = 1;
          }
          else if (telnet && c == 255) iac = true;
          else if (c < 0 || (telnet && c == 4)) break;
          else if (!telnet || c != 0) pin.write(c);
        }
      } catch (Exception ex) {
        // do nothing
      }
      log.info("Connection from "+cname+" closed");
      close(in);
      close(out);
      close(client);
      clientThreads.remove(this);
      client = null;
      out = null;
    }

    void write(int c) {
      if (!negotiated) return;
      try {
        if (out != null) {
          out.write(c);
          out.flush();
        }
      } catch (IOException ex) {
        // do nothing
      }
    }

    void close() {
      close(client);
    }

    void close(Closeable x) {
      try {
        if (x != null) x.close();
      } catch (IOException ex) {
        // do nothing
      }
    }

  }

}
