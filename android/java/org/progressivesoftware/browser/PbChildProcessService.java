// SPDX-License-Identifier: AGPL-3.0-only
// Pure-FOSS zero-Gradle Android ChildProcessService host for Progressive Browser's
// direct //content/ embedder (Chromium Critique #21).
//
// Bound by Android under `android:isolatedProcess="true"` (zero filesystem,
// zero network, zero IPC permissions beyond Binder FDs passed by the browser
// process) to run Chromium renderer/utility subprocesses outside the browser PID.
package org.progressivesoftware.browser;

import android.app.Service;
import android.content.Intent;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;

public class PbChildProcessService extends Service {
    public static final int TRANSACTION_LAUNCH_CHILD = IBinder.FIRST_CALL_TRANSACTION;
    private static volatile boolean sLibraryLoaded = false;

    private static native int nativeRunChildProcess(String[] commandLine, int[] fdKeys, int[] fds);

    private static synchronized void ensureNativeLibraryLoaded() {
        if (!sLibraryLoaded) {
            System.loadLibrary("pb_content");
            sLibraryLoaded = true;
        }
    }

    private final Binder mBinder = new Binder() {
        @Override
        protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
                throws RemoteException {
            if (code == TRANSACTION_LAUNCH_CHILD) {
                final String[] argv = data.createStringArray();
                final int[] fdKeys = data.createIntArray();
                final int fdCount = data.readInt();
                final int[] rawFds = new int[Math.max(0, fdCount)];
                for (int i = 0; i < rawFds.length; ++i) {
                    ParcelFileDescriptor pfd = data.readFileDescriptor();
                    rawFds[i] = (pfd != null) ? pfd.detachFd() : -1;
                }
                ensureNativeLibraryLoaded();
                Thread worker = new Thread(() -> {
                    int rc = nativeRunChildProcess(
                            argv != null ? argv : new String[0],
                            fdKeys != null ? fdKeys : new int[0],
                            rawFds);
                    System.exit(rc);
                }, "PbChildMain");
                worker.start();
                if (reply != null) {
                    reply.writeNoException();
                    reply.writeInt(1);
                }
                return true;
            }
            return super.onTransact(code, data, reply, flags);
        }
    };

    @Override
    public IBinder onBind(Intent intent) {
        return mBinder;
    }
}
