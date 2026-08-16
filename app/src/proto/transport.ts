/**
 * The seam: 64-byte frames in, 64-byte frames out, and nothing above this knows
 * what a browser is.
 *
 * Everything from `client.ts` upward -- the verbs, the config editing, the whole
 * UI -- is written against this interface and nothing else. Two things fall out
 * of that, and both are the reason it exists:
 *
 *   - `mock.ts` implements it in pure TypeScript, so the entire app is
 *     developable and testable with no board attached.
 *   - If this ever needs to be a native app (Tauri, or anything else that can
 *     reach hidapi), only this interface gets a new implementation. Not one line
 *     of the UI moves.
 *
 * Deliberately dumb: no retries, no framing, no idea what a verb is. Sequencing
 * and timeouts belong to `client.ts`, because they are protocol policy and the
 * mock has to exhibit them identically for the contract test to mean anything.
 */

export interface Transport {
  /** Short human-readable identity, for the connection bar. */
  readonly label: string;

  /**
   * Push one frame toward the device. Resolves once it has been handed over,
   * which is not the same as it having been answered -- responses arrive
   * through the receiver.
   */
  send(frame: Uint8Array): Promise<void>;

  /**
   * Install the sink for device-to-host frames. Called once, by the client,
   * before any `send`.
   *
   * A callback rather than a queue the client polls, because the underlying
   * WebHID API is itself an event, and the protocol is strictly one request in,
   * one response out -- there is no stream to buffer.
   */
  setReceiver(receive: (frame: Uint8Array) => void): void;

  /** Release the device. Idempotent. */
  close(): Promise<void>;
}

/** Something went wrong at the transport layer -- the device vanished, was never
 *  opened, or the browser refused. Distinct from a device that answered with a
 *  refusal, which is a `ProtoError`. */
export class TransportError extends Error {}
