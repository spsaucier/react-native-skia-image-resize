import { useState } from 'react';
import { Button, StyleSheet, Text, View } from 'react-native';
import { resizeFile } from 'react-native-skia-image-resize';

export default function App() {
  const [message, setMessage] = useState('Resize a photo before upload.');

  return (
    <View style={styles.container}>
      <Text style={styles.title}>react-native-skia-image-resize</Text>
      <Text style={styles.body}>{message}</Text>
      <Button
        title="Call resizeFile"
        onPress={() => {
          resizeFile('/no/such/photo.jpg', { maxWidth: 1920, maxHeight: 1920 })
            .then((result) => {
              setMessage(
                `${result.status} ${result.output.width}x${result.output.height}`
              );
            })
            .catch((error: Error & { code?: string }) => {
              setMessage(`${error.code ?? 'ERROR'}: ${error.message}`);
            });
        }}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  container: {
    flex: 1,
    alignItems: 'center',
    justifyContent: 'center',
    padding: 24,
    gap: 12,
  },
  title: {
    fontSize: 18,
    fontWeight: '600',
  },
  body: {
    textAlign: 'center',
  },
});
