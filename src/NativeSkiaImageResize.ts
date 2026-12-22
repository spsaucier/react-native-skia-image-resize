import { TurboModuleRegistry, type TurboModule } from 'react-native';

export interface Spec extends TurboModule {
  resizeFile(path: string, options: Object): Promise<Object>;
}

export default TurboModuleRegistry.getEnforcing<Spec>('SkiaImageResize');
