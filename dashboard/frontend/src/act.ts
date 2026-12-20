// Runs an API call and shows its error (or a short success note) as a toast; never fails silently.
// `success` is a text or a function of the result; a text starting with "WARNING" is shown as a warning.
export type Act = <T>(call: Promise<T>, success?: string | ((result: T) => string)) => Promise<T | undefined>
